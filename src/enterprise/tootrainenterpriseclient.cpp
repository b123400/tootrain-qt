#include "tootrainenterpriseclient.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QMessageBox>
#include <QTimer>

#include "../statusimageloader.h"
#include "../streammanager.h"
#include "slackinfocache.h"
#include "slackstatus.h"
#include "tootrainchannelsubscriptions.h"
#include "tootrainserver.h"
#include "tootrainslackaccount.h"

// Says something that has happened, without waiting for the user: these come
// from the connection's own callbacks, which a nested event loop would hold up.
static void tell(const QString &text, const QString &detail) {
    auto box = new QMessageBox(QMessageBox::Warning, "TootRain", text);
    box->setInformativeText(detail);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setWindowModality(Qt::ApplicationModal);
    box->show();
}

TootRainEnterpriseClient::TootRainEnterpriseClient(QObject *parent)
    : QObject{parent}
    , centrifuge("TootRain-qt", QCoreApplication::applicationVersion())
{
    connect(&centrifuge, &CentrifugoClient::connected, this, [](QString clientId) {
        qDebug() << "TootRain: connected as" << clientId;
    });
    connect(&centrifuge, &CentrifugoClient::connecting, this, [](int code, QString reason) {
        qDebug() << "TootRain: connecting" << code << reason;
    });
    connect(&centrifuge, &CentrifugoClient::disconnected, this, &TootRainEnterpriseClient::onDisconnected);
    connect(&centrifuge, &CentrifugoClient::subscribed, this, [](QString channel) {
        qDebug() << "TootRain: listening to" << channel;
    });
    connect(&centrifuge, &CentrifugoClient::unsubscribed, this, [](QString channel) {
        qDebug() << "TootRain: stopped listening to" << channel;
    });
    connect(&centrifuge, &CentrifugoClient::publication, this, &TootRainEnterpriseClient::didReceive);
}

void TootRainEnterpriseClient::applicationDidFinishLaunching() {
    TootRainServer::refreshSystemConstants();
    refreshSessionInBackground();
    refreshSlackInfoInBackground();
    scheduleConnectionUpdate();
}

// Checks the saved session against the server's own view of it. What comes
// back says which Slack accounts the session still holds, and the accounts it
// does not name are the ones an administrator has logged out: they are marked
// as needing authentication.
//
// Only the server's own word that it has no such session is taken as the
// session being gone. Anything else (no network, a server not answering)
// leaves everything to be asked about again rather than throwing away a token
// that is almost certainly still good.
void TootRainEnterpriseClient::refreshSessionInBackground() {
    QObject owner;
    if (TootRainSlackAccount::allAccounts(&owner).isEmpty()) return;
    if (TootRainServer::sessionToken().isEmpty()) {
        // Workspaces with no session to reach the server by. Whatever became
        // of the token, they can only be authorised again.
        TootRainSlackAccount::markAllNeedingAuthentication();
        return;
    }
    TootRainServerAPI::shared().session([this](QJsonObject overview, QString error) {
        if (error == TootRainServerAPI::sessionGoneError()) {
            qDebug() << "TootRain: the server does not know this session, every workspace needs authorising again";
            TootRainSlackAccount::forgetSession();
            showSessionIsGoneAlert();
            return;
        }
        if (!error.isEmpty()) {
            qDebug() << "TootRain: leaving this session alone until the server can be asked again:" << error;
            return;
        }
        qDebug() << "TootRain: the server holds" << overview.value("slack")["linkages"].toArray().size() << "Slack account(s) on this session";
        syncAccountsWithOverviewAndTellUser(overview);
        // Now that every workspace is named by a linkage id and has the
        // channels the server holds for it, the app can say what it means to
        // be listening to, which is not the same thing, since a workspace
        // switched off is in the first and not in the second.
        TootRainChannelSubscriptions::shared().scheduleSync();
    });
}

void TootRainEnterpriseClient::syncAccountsWithOverviewAndTellUser(const QJsonObject &overview) {
    showLostAccountsAlert(TootRainSlackAccount::reconcile(overview));
}

void TootRainEnterpriseClient::refreshSlackInfoInBackground() {
    QObject owner;
    for (TootRainSlackAccount *account : TootRainSlackAccount::allAccounts(&owner)) {
        QString teamName = account->teamName;
        SlackInfoCache::shared().refresh(account->teamId, account->accessToken, [=](QString error) {
            if (!error.isEmpty()) qDebug() << "TootRain: could not refresh Slack info for" << teamName << error;
        });
    }
}

bool TootRainEnterpriseClient::isAccountUsingTootRainServer(Account *account) {
    return qobject_cast<TootRainSlackAccount *>(account) != nullptr;
}

bool TootRainEnterpriseClient::accountNeedsAuthentication(Account *account) {
    auto slackAccount = qobject_cast<TootRainSlackAccount *>(account);
    return slackAccount && slackAccount->needsAuthentication;
}

void TootRainEnterpriseClient::startStreaming(Account *account) {
    if (!isAccountUsingTootRainServer(account)) return;
    refusedToken.clear();
    TootRainChannelSubscriptions::shared().scheduleSync();
    scheduleConnectionUpdate();
}

void TootRainEnterpriseClient::stopStreaming(Account *account) {
    if (!isAccountUsingTootRainServer(account)) return;
    TootRainChannelSubscriptions::shared().scheduleSync();
    scheduleConnectionUpdate();
}

void TootRainEnterpriseClient::accountStreamingStateChanged(Account *account) {
    if (!isAccountUsingTootRainServer(account)) return;
    TootRainChannelSubscriptions::shared().scheduleSync(true);
}

void TootRainEnterpriseClient::scheduleConnectionUpdate() {
    if (hasScheduledConnectionUpdate) return;
    hasScheduledConnectionUpdate = true;
    QTimer::singleShot(0, this, [this]() {
        hasScheduledConnectionUpdate = false;
        updateConnection();
    });
}

void TootRainEnterpriseClient::updateConnection() {
    QString token = TootRainServer::sessionToken();
    // A connection is wanted for a workspace the server still knows about,
    // and switched on. With every workspace off there is nothing in the
    // session's set for the server to send, so there is nothing for a socket
    // to carry either.
    QObject owner;
    if (token.isEmpty() || TootRainChannelSubscriptions::listeningAccounts(&owner).isEmpty()) {
        disconnectFromServer();
        return;
    }
    if (token == refusedToken) {
        qDebug() << "TootRain: not connecting, the server turned this session away for good";
        return;
    }
    if (isOpen && connectedToken == token) return;

    // No Centrifugo token: the app session token in the header is what the
    // server's connect proxy authenticates, and it answers with the channels
    // this session may hear.
    QUrl endpoint = TootRainServer::centrifugoWebSocketUrl();
    qDebug() << "TootRain: connecting to" << endpoint.toString();
    isOpen = true;
    connectedToken = token;
    // There is a session again, so the next one to go is news again.
    hasSaidTheSessionIsGone = false;
    centrifuge.connectToServer(endpoint, {
        {"Authorization", "Bearer " + token.toUtf8()},
        {"User-Agent", TootRainServer::userAgent().toUtf8()},
    });
}

void TootRainEnterpriseClient::disconnectFromServer() {
    if (!isOpen) return;
    qDebug() << "TootRain: disconnecting from the TootRain server";
    centrifuge.disconnectFromServer();
    isOpen = false;
    connectedToken.clear();
}

// The server will not take this connection back, which makes this the last
// the app hears of it.
void TootRainEnterpriseClient::onDisconnected(int code, const QString &reason) {
    isOpen = false;
    refusedToken = connectedToken;
    connectedToken.clear();
    qDebug() << "TootRain: the server will not take this connection back" << code << reason;

    // An invalid token, permission denied, and the server's own code for a
    // session it does not know: logging in again is the only way back. Any
    // other is terminal for a reason logging in again would not change, a
    // limit, or a server that is not serving right now.
    if (code != 3500 && code != 3507 && code != 4501) return;
    // The token is worth nothing now, so it goes: the next log-in makes a new
    // session instead of offering this one again.
    TootRainSlackAccount::forgetSession();
    refusedToken.clear();
    showSessionIsGoneAlert();
}

// Said wherever the app finds out that the session has gone: the connection
// refused, the event, or the server answering that it has no such session.
// Nothing else in the app would say so: the rain would simply stop.
//
// Nothing is said when there is no workspace left to authorise, which is the
// user having just removed their last one: that takes the session with it, and
// they know.
void TootRainEnterpriseClient::showSessionIsGoneAlert() {
    QObject owner;
    if (TootRainSlackAccount::allAccounts(&owner).isEmpty() || hasSaidTheSessionIsGone) return;
    hasSaidTheSessionIsGone = true;
    tell(tr("TootRain stopped listening to Slack."),
         tr("The TootRain server no longer knows this TootRain session. Please log in with Slack again."));
}

// One alert however many workspaces there are: a server giving up two of them
// in a breath should not cost the user two dialogs.
void TootRainEnterpriseClient::showLostAccountsAlert(const QStringList &teamNames) {
    if (teamNames.isEmpty()) return;
    if (teamNames.size() == 1) {
        tell(tr("TootRain stopped showing comments from %1.").arg(teamNames.first()),
             tr("The TootRain server no longer has this Slack workspace. Please log in with Slack again."));
    } else {
        tell(tr("TootRain stopped showing comments from %1 Slack workspaces.").arg(teamNames.size()),
             tr("%1 — the TootRain server no longer has these Slack workspaces. Please log in with Slack again.")
                 .arg(teamNames.join(", ")));
    }
}

// What arrives on the connection: something to show, or something that has
// happened. What cannot be read costs that one payload.
void TootRainEnterpriseClient::didReceive(const QString &channel, const QJsonObject &payload) {
    if (auto message = TootRainProtocol::slackMessage(payload)) {
        showMessage(*message);
    } else if (auto event = TootRainProtocol::event(payload)) {
        switch (event->kind) {
        case TootRainProtocol::Event::SlackMembershipRemoved:
            handleMembershipRemoval(event->teamId, event->channelId);
            break;
        case TootRainProtocol::Event::LinkageRemoved:
            handleLinkageRemoval(event->linkageId);
            break;
        case TootRainProtocol::Event::SessionRemoved:
            handleSessionRemoval();
            break;
        }
    } else {
        qDebug().noquote() << "TootRain: could not read what arrived on" << channel << QJsonDocument(payload).toJson(QJsonDocument::Compact);
    }
}

void TootRainEnterpriseClient::showMessage(const TootRainProtocol::SlackMessage &message) {
    // A message whose words are somewhere this app does not look, a file with
    // nothing written with it being the usual one.
    if (message.text.isEmpty()) return;
    QObject owner;
    TootRainSlackAccount *account = TootRainSlackAccount::accountWithTeamId(message.teamId, &owner);
    if (!account) {
        qDebug() << "TootRain: ignoring a message from" << message.teamId << "which is not a workspace this app has";
        return;
    }
    // A message already on its way when the user switched the workspace off.
    if (!TootRainChannelSubscriptions::isListening(account)) return;
    // Belongs to the stream manager, which shows it once its pictures are in
    // and lets it go. Two messages arriving together may land in either order.
    auto status = new SlackStatus(message, account, &StreamManager::shared());
    if (status->isReady()) {
        StatusImageLoader::shared().loadEmojisForStatus(status);
    } else {
        status->prepare([status]() {
            StatusImageLoader::shared().loadEmojisForStatus(status);
        });
    }
}

// The server let the membership go before saying so, so what is left is to
// stop remembering the channel as picked (the next statement of the whole set
// would otherwise ask for it back) and to tell the user.
//
// It says this to every connection the session has, the one whose request
// caused it included, so each check below keeps an alert from announcing what
// the user did a moment ago.
void TootRainEnterpriseClient::handleMembershipRemoval(const QString &teamId, const QString &channelId) {
    QObject owner;
    TootRainSlackAccount *account = TootRainSlackAccount::accountWithTeamId(teamId, &owner);
    if (!account) {
        qDebug() << "TootRain: the server dropped" << channelId << "of" << teamId << "which is not a workspace this app has";
        return;
    }
    // Switched off: its pairs were taken off the server by this app, and the
    // picks are kept here to go back up when it is switched on again.
    if (!TootRainChannelSubscriptions::isListening(account)) return;
    qDebug() << "TootRain:" << channelId << "of" << teamId << "is no longer being listened to";
    // What it was called, while it is still written down. The cache is asked
    // second, since a channel picked under an older name is better named by
    // what the user picked than by what it is called now.
    QString name = account->channels.value_or(QVariantMap()).value(channelId).toString();
    if (name.isEmpty()) name = SlackInfoCache::shared().channel(channelId, teamId)["name"].toString();
    if (name.isEmpty()) name = channelId;
    // Already off what the app holds, so a set this app stated has settled.
    if (!TootRainChannelSubscriptions::shared().removeSavedChannel(channelId, account)) return;
    // The same echo arriving before the answer to the request that caused it,
    // which is in fact the usual order.
    if (TootRainChannelSubscriptions::shared().isStating()) return;
    // Gathered for a moment, so a workspace losing several channels at once (a
    // linkage taken away drops every channel it held) costs one alert rather
    // than a dialog apiece.
    lostChannelNames[teamId].append(name);
    if (hasScheduledLossAlert) return;
    hasScheduledLossAlert = true;
    QTimer::singleShot(500, this, &TootRainEnterpriseClient::showScheduledLostChannelsAlerts);
}

void TootRainEnterpriseClient::showScheduledLostChannelsAlerts() {
    hasScheduledLossAlert = false;
    const QMap<QString, QStringList> lost = lostChannelNames;
    lostChannelNames.clear();
    for (auto it = lost.constBegin(); it != lost.constEnd(); ++it) {
        QObject owner;
        TootRainSlackAccount *account = TootRainSlackAccount::accountWithTeamId(it.key(), &owner);
        // A workspace gone from the session drops every channel it held on the
        // way out, and the user has been told about the workspace.
        if (!account || account->needsAuthentication) continue;
        const QStringList &names = it.value();
        if (names.size() == 1) {
            tell(tr("TootRain stopped showing comments from #%1.").arg(names.first()),
                 tr("The TootRain bot is no longer in this channel of %1, or the channel itself is gone. It has been taken off this workspace's channels.")
                     .arg(account->teamName));
        } else {
            QStringList channels;
            for (const QString &name : names) channels.append("#" + name);
            tell(tr("TootRain stopped showing comments from %1 channels of %2.").arg(names.size()).arg(account->teamName),
                 tr("%1 — the TootRain bot is no longer in these channels, or they are gone. They have been taken off this workspace's channels.")
                     .arg(channels.join(", ")));
        }
    }
}

// A workspace the server has stopped holding, which can only be authorised
// again.
void TootRainEnterpriseClient::handleLinkageRemoval(int linkageId) {
    QObject owner;
    TootRainSlackAccount *dropped = nullptr;
    bool anyStillLinked = false;
    for (TootRainSlackAccount *account : TootRainSlackAccount::allAccounts(&owner)) {
        if (account->linkageId == linkageId) {
            dropped = account;
        } else if (!account->needsAuthentication) {
            anyStillLinked = true;
        }
    }
    if (!dropped) {
        // Usually the echo of this app's own removal. Otherwise, rather than
        // guess which workspace it was (an account waiting for its first
        // session overview has no id), ask what the session holds.
        qDebug() << "TootRain: the server dropped linkage" << linkageId << "which this app does not have";
        refreshSessionInBackground();
        return;
    }
    qDebug() << "TootRain: the server has dropped" << dropped->teamName << "which has to be authorised again";
    dropped->needsAuthentication = true;
    dropped->linkageId = 0;
    dropped->save();
    TootRainSlackAccount::notifyAccountsChanged();
    if (anyStillLinked) {
        updateConnection();
    } else {
        // The last linkage takes the session with it. session_removed comes
        // next on this connection, left open to hear it, and this says it.
        hasSaidTheSessionIsGone = true;
    }
    showLostAccountsAlert({dropped->teamName});
}

// The last thing the connection will carry: the session itself is going. The
// token is worth nothing after this, and whatever is still linked can only be
// authorised on a new session.
void TootRainEnterpriseClient::handleSessionRemoval() {
    qDebug() << "TootRain: the server is giving up this session";
    disconnectFromServer();
    TootRainSlackAccount::forgetSession();
    showSessionIsGoneAlert();
}
