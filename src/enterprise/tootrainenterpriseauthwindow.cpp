#include "tootrainenterpriseauthwindow.h"

#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QTcpServer>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>

#include "slackapiclient.h"
#include "slackinfocache.h"
#include "tootrainprotocol.h"
#include "tootrainserver.h"

TootRainEnterpriseAuthWindow::TootRainEnterpriseAuthWindow(const QString &teamId, QWidget *parent)
    : QDialog(parent)
    , teamId(teamId)
{
    setWindowTitle(tr("Log in with Slack"));
    statusLabel = new QLabel(tr("Please log in with Slack in your browser."), this);
    // Spins while the workspace is read, after the browser has come back.
    loadingIndicator = new QProgressBar(this);
    loadingIndicator->setRange(0, 0);
    loadingIndicator->setTextVisible(false);
    loadingIndicator->setAccessibleName(tr("Loading"));
    loadingIndicator->hide();
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &TootRainEnterpriseAuthWindow::reject);
    auto layout = new QVBoxLayout(this);
    layout->addWidget(statusLabel);
    layout->addWidget(loadingIndicator);
    layout->addWidget(buttons);

    // The loopback address by number, which the server insists on: a name
    // could be made to point somewhere else. The path is one nobody else
    // knows, so another program on this machine cannot pass for the browser
    // coming back.
    QString path = "/slack-login/" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    httpServer.route(path, [this](const QHttpServerRequest &request) {
        QUrlQuery query = request.query();
        // Read on the next turn of the event loop, after the browser has its
        // answer.
        QTimer::singleShot(0, this, [this, query]() { handleCallback(query); });
        QString error = query.queryItemValue("message", QUrl::FullyDecoded);
        if (error.isEmpty()) error = query.queryItemValue("error", QUrl::FullyDecoded);
        QString text = error.isEmpty() ? tr("Logged in, please go back to TootRain.") : error;
        return QHttpServerResponse("text/html; charset=utf-8",
                                   "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>TootRain</title></head><body><p>"
                                   + text.toHtmlEscaped().toUtf8() + "</p></body></html>");
    });
    auto tcpServer = new QTcpServer(this);
    if (!tcpServer->listen(QHostAddress::LocalHost) || !httpServer.bind(tcpServer)) {
        // Nowhere for the browser to come back to, so there is no log-in.
        QTimer::singleShot(0, this, [this, tcpServer]() { finish(nullptr, tcpServer->errorString()); });
        return;
    }
    redirectUrl = QUrl(QString("http://127.0.0.1:%1%2").arg(tcpServer->serverPort()).arg(path));
    QDesktopServices::openUrl(logInUrl());
}

void TootRainEnterpriseAuthWindow::reject() {
    if (!isLinking) QDialog::reject();
}

QUrl TootRainEnterpriseAuthWindow::logInUrl() const {
    QUrlQuery query;
    // Percent-encoded, so a `+` in the token is not read as a space.
    QString token = TootRainServer::sessionToken();
    if (!token.isEmpty()) query.addQueryItem("token", QString::fromLatin1(QUrl::toPercentEncoding(token)));
    if (!teamId.isEmpty()) query.addQueryItem("team", QString::fromLatin1(QUrl::toPercentEncoding(teamId)));
    query.addQueryItem("redirect", QString::fromLatin1(QUrl::toPercentEncoding(redirectUrl.toString())));
    QUrl url = TootRainServer::logInWithSlackUrl();
    url.setQuery(query);
    return url;
}

void TootRainEnterpriseAuthWindow::handleCallback(const QUrlQuery &query) {
    if (hasFinished) return;
    raise();
    activateWindow();
    auto value = [&](const QString &name) {
        return query.queryItemValue(name, QUrl::FullyDecoded);
    };
    if (!value("error").isEmpty()) {
        handleFailure(value("error"), value("message"), TootRainProtocol::webUrl(value("help_url")));
        return;
    }
    QString slackAccessToken = value("slack_access_token");
    QString sessionToken = value("token");
    if (slackAccessToken.isEmpty() || sessionToken.isEmpty()) {
        finish(nullptr, tr("The TootRain server did not send back a Slack token."));
        return;
    }
    // The linkage id is what lets the app give this account up again. An
    // answer without one still links the account; it just has to be asked
    // for again, by the session overview at the next launch.
    int linkageId = value("id").toInt();
    if (!linkageId) qDebug() << "TootRain: the log-in sent back no linkage id";
    link(slackAccessToken, sessionToken, linkageId);
}

// The log-in did not work. Everything but a session the server cannot place
// is the person's to read; that one the app answers itself, once, by starting
// the log-in over with no session at all.
void TootRainEnterpriseAuthWindow::handleFailure(const QString &code, const QString &message, const QUrl &helpUrl) {
    if (code != "invalid_app_session" || hasStartedOver || TootRainServer::sessionToken().isEmpty()) {
        finish(nullptr, message.isEmpty() ? tr("The TootRain server refused the log-in: %1").arg(code) : message, helpUrl);
        return;
    }
    hasStartedOver = true;
    qDebug() << "TootRain: the server does not know our app session, starting a new one";
    TootRainServer::setSessionToken(QString());
    QDesktopServices::openUrl(logInUrl());
}

// Saves both tokens, works out which workspace was authorised, and fills the
// caches the renderer will need before anything connects.
void TootRainEnterpriseAuthWindow::link(const QString &slackAccessToken, const QString &sessionToken, int linkageId) {
    hasFinished = true;
    isLinking = true;
    statusLabel->setText(tr("Loading channels…"));
    loadingIndicator->show();
    QPointer<TootRainEnterpriseAuthWindow> self(this);
    SlackAPIClient::shared().identity(slackAccessToken, [=](QJsonObject identity, QString error) {
        if (!self) return;
        if (!error.isEmpty()) {
            finish(nullptr, error);
            return;
        }
        TootRainServer::setSessionToken(sessionToken);

        QString teamId = identity.value("team_id").toString();
        auto account = new TootRainSlackAccount(teamId,
                                                identity.value("team").toString(teamId),
                                                QUrl(identity.value("url").toString()).host(),
                                                identity.value("user_id").toString(),
                                                identity.value("user").toString(),
                                                this);
        account->linkageId = linkageId;
        account->accessToken = slackAccessToken;
        // Saving a fresh row is also what clears any needs-authentication mark
        // this workspace was carrying, which is the point of logging in again.
        account->save();
        TootRainSlackAccount::notifyAccountsChanged();

        SlackInfoCache::shared().refresh(teamId, slackAccessToken, [=](QString error) {
            if (!self) return;
            finish(error.isEmpty() ? account : nullptr, error);
        });
    });
}

void TootRainEnterpriseAuthWindow::finish(TootRainSlackAccount *account, const QString &error, const QUrl &helpUrl) {
    hasFinished = true;
    isLinking = false;
    // Closed before anything is said, so what the caller shows next is not
    // behind this window. The window itself outlives the call.
    done(account ? QDialog::Accepted : QDialog::Rejected);
    if (account) {
        emit authenticated(account);
    } else {
        emit failed(error, helpUrl);
    }
}

void TootRainEnterpriseAuthWindow::presentLogInError(QWidget *parent, const QString &error, const QUrl &helpUrl) {
    QMessageBox box(QMessageBox::Warning, "TootRain", error, QMessageBox::Ok, parent);
    QPushButton *help = helpUrl.isEmpty() ? nullptr : box.addButton(tr("Open Help"), QMessageBox::HelpRole);
    box.exec();
    if (help && box.clickedButton() == help) QDesktopServices::openUrl(helpUrl);
}
