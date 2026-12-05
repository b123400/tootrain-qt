#ifndef TOOTRAINPROTOCOL_H
#define TOOTRAINPROTOCOL_H

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <QUrl>
#include <QVariantMap>
#include <optional>

// What the TootRain server sends, read out of its JSON: the answers about a
// session's channel memberships, and what arrives on the connection, in the
// shapes of the server's `docs/stream-schema.md`. Nothing here is trusted to
// be there: what cannot be read costs one message, never the connection.
namespace TootRainProtocol {

// The entries of `memberships` or `rejected` that belong to one Slack account
// of the session.
QJsonArray ofLinkage(const QJsonArray &entries, int linkageId);

// Slack's channel ids, and what Slack last called each of them. A channel the
// server knows no name for is named by its id, so there is always something to
// show.
QVariantMap channelNames(const QJsonArray &memberships);

// What one Slack account of the session is to keep of the server's answer to
// a statement of the whole set: what it ended up holding, except where the
// server answered `upstream_error`. Centrifugo or Slack was out of reach, which
// says nothing about the channel, so it stays as `asked`, the channels the app
// stated for this account, has it: kept under that name if it was to be added,
// left out if it was to be taken away, though the server put its row back. The
// next statement asks again.
QVariantMap channelsToKeep(const QJsonObject &update, int linkageId, const QVariantMap &asked);

// The rejections of one answer that were refused for the same reason, which is
// how they are shown: the reason once, and the channels it goes for under it.
struct RejectionGroup {
    QString code;
    QString detail;
    QStringList channelIds;
    // Where the server's help says what to do about it, when it sent a page.
    QUrl helpUrl;
};

// One group per reason, in the order the reasons first appear. Two
// `slack_error`s with different details are different reasons.
QList<RejectionGroup> groupedRejections(const QJsonArray &rejections);

// An address the server sent that ends up in the user's browser, or is
// fetched: only a web address is taken.
QUrl webUrl(const QString &string);

// One message somebody sent in a Slack channel.
struct SlackMessage {
    QString text;
    // Slack's id for the message and its time at once.
    QString ts;
    QString channelId;
    QString teamId;
    // Empty on a message with nobody behind it, a workspace's own bot being
    // the usual one.
    QString userId;
    // Names for the people, channels and user groups the message is written by
    // or mentions, by id. The server sends the author's name, from Slack's
    // event; the rest are read so that it can start without an app update.
    QHash<QString, QString> userNames;
    QHash<QString, QString> channelNames;
    QHash<QString, QString> userGroupNames;
    // The author's picture, by id, from Slack's event.
    QHash<QString, QUrl> userAvatars;
    // What each emoji in the message looks like, by name, from its blocks: the
    // only place an emoji from another organisation in a shared channel can be
    // found.
    QHash<QString, QUrl> emojiUrls;
    QHash<QString, QString> emojiUnicode;
};

// The message a payload carries, when it is one from Slack that says where it
// came from.
std::optional<SlackMessage> slackMessage(const QJsonObject &payload);

// Something that has happened rather than something to show, to this app
// session or in one of the services behind it. Each has gone at the server's
// end by the time it arrives.
struct Event {
    enum Kind {
        // A channel of one Slack workspace this session has stopped hearing.
        SlackMembershipRemoved,
        LinkageRemoved,
        // The last thing the connection will carry.
        SessionRemoved,
    };
    Kind kind;
    QString teamId;
    QString channelId;
    int linkageId = 0;
};

// The event a payload carries, when it is one this version knows and it says
// what it is about.
std::optional<Event> event(const QJsonObject &payload);

}

#endif // TOOTRAINPROTOCOL_H
