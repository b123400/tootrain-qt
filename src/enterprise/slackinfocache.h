#ifndef SLACKINFOCACHE_H
#define SLACKINFOCACHE_H

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QUrl>
#include <functional>

// The workspace information a Slack message has to be rendered with: who wrote
// it, what its custom emoji look like, and the names behind the channel and
// user group ids a message mentions. A message arrives with ids only, so the
// emoji are fetched up front: once when a workspace is linked, before the app
// connects, and again in the background on every launch. Lookups in between
// are served from the copy on disk.
//
// People, channels and user groups are not fetched up front: a large workspace
// has thousands of people and channels, more than Slack's rate limit lets a
// refresh list. A message that is written by or mentions one this has never
// seen looks it up on its own (every user group at once, Slack having no way
// to ask for one), and the channel picker caches the channels the account is
// in, and opens on them, so that there is a list to read before Slack has
// answered.
//
// People and channels are in the shapes `SlackAPIClient` gives them.
class SlackInfoCache : public QObject
{
    Q_OBJECT
public:
    static SlackInfoCache &shared() {static SlackInfoCache cache; return cache;}

    // What is cached, empty when nothing is.
    QJsonObject user(const QString &id, const QString &teamId);
    QUrl emojiUrl(const QString &name, const QString &teamId);
    QJsonObject channel(const QString &id, const QString &teamId);
    QJsonObject userGroup(const QString &id, const QString &teamId);

    // Every channel known, as Slack listed them. What the channel picker shows
    // while it asks Slack for the list again.
    QJsonArray channels(const QString &teamId);

    // Fetches this workspace's emoji and replaces what is on disk, keeping the
    // cached people, channels and user groups as they are. `error` is empty
    // when it has.
    void refresh(const QString &teamId, const QString &accessToken, std::function<void (QString error)> callback);

    // Asks Slack about what a message is written by or mentions by id alone,
    // and caches what it says. Whatever Slack will not answer about (a private
    // channel the account is not in, a rate limit, no network) is left out, and
    // the message shows its id: nothing here is worth an alert. User groups
    // come all at once or not at all: there is no asking about one.
    void lookUpUsers(const QStringList &ids, const QString &teamId, const QString &accessToken, std::function<void ()> done);
    void lookUpChannels(const QStringList &ids, const QString &teamId, const QString &accessToken, std::function<void ()> done);
    void lookUpUserGroups(const QString &teamId, const QString &accessToken, std::function<void ()> done);

    // Replaces everything cached for a workspace, as a refresh does.
    void update(const QJsonArray &users, const QJsonArray &emoji, const QJsonArray &channels,
                const QJsonArray &userGroups, const QString &teamId);

    // Keeps the cached channels in step with the channels the picker has just
    // been told this account is in, so that the next picker opens on what Slack
    // last said. That list is only the joined ones, so the rest are kept, as
    // not joined, for the names a message can mention them by.
    void updateJoinedChannels(const QJsonArray &joined, const QString &teamId);

    // Adds or replaces one channel or one person, as a lookup by id brings it,
    // and replaces every user group, as a lookup brings them all at once.
    void updateChannel(const QJsonObject &channel, const QString &teamId);
    void updateUser(const QJsonObject &user, const QString &teamId);
    void updateUserGroups(const QJsonArray &userGroups, const QString &teamId);

    void removeCache(const QString &teamId);

private:
    explicit SlackInfoCache(QObject *parent = nullptr) : QObject{parent} {}

    // What was last read from or written to disk, and the lookup tables built
    // from it.
    struct Index {
        QJsonObject snapshot;
        QHash<QString, QJsonObject> users;
        QHash<QString, QUrl> emoji;
        QHash<QString, QJsonObject> channels;
        QHash<QString, QJsonObject> userGroups;
    };

    static Index makeIndex(const QJsonObject &snapshot);
    const Index &index(const QString &teamId);
    void store(const QJsonObject &snapshot);
    // Replaces one part of what is cached, keeping the rest, even for a
    // workspace nothing else is cached for yet.
    void storeOver(const QString &teamId, const QString &key, const QJsonArray &value);
    static QJsonArray replacingById(const QJsonArray &entries, const QJsonObject &entry);
    static QString filePath(const QString &teamId);

    QHash<QString, Index> indexes;
};

#endif // SLACKINFOCACHE_H
