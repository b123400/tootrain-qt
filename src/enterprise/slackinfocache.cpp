#include "slackinfocache.h"

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>

#include "slackapiclient.h"

QJsonObject SlackInfoCache::user(const QString &id, const QString &teamId) {
    return index(teamId).users.value(id);
}

QUrl SlackInfoCache::emojiUrl(const QString &name, const QString &teamId) {
    return index(teamId).emoji.value(name);
}

QJsonObject SlackInfoCache::channel(const QString &id, const QString &teamId) {
    return index(teamId).channels.value(id);
}

QJsonObject SlackInfoCache::userGroup(const QString &id, const QString &teamId) {
    return index(teamId).userGroups.value(id);
}

QJsonArray SlackInfoCache::channels(const QString &teamId) {
    return index(teamId).snapshot["channels"].toArray();
}

void SlackInfoCache::refresh(const QString &teamId, const QString &accessToken, std::function<void (QString error)> callback) {
    if (accessToken.isEmpty()) {
        callback(tr("This Slack workspace has no access token, please log in again."));
        return;
    }
    SlackAPIClient::shared().emoji(accessToken, [=](QJsonArray emoji, QString error) {
        if (!error.isEmpty()) {
            callback(error);
            return;
        }
        // Read only now: the picker or a lookup may have cached people,
        // channels or user groups while Slack was being asked for the emoji.
        const QJsonObject current = index(teamId).snapshot;
        update(current["users"].toArray(), emoji, current["channels"].toArray(), current["userGroups"].toArray(), teamId);
        qDebug() << "TootRain: cached" << emoji.size() << "emoji for" << teamId;
        callback(QString());
    });
}

void SlackInfoCache::lookUpUsers(const QStringList &ids, const QString &teamId, const QString &accessToken, std::function<void ()> done) {
    if (ids.isEmpty() || accessToken.isEmpty()) {
        done();
        return;
    }
    // One at a time, as Slack's rate limit would have it.
    SlackAPIClient::shared().user(accessToken, ids.first(), [=](QJsonObject user, QString error) {
        if (error.isEmpty()) {
            updateUser(user, teamId);
        } else {
            qDebug() << "TootRain: could not look up user" << ids.first() << "of" << teamId << error;
        }
        lookUpUsers(ids.mid(1), teamId, accessToken, done);
    });
}

void SlackInfoCache::lookUpChannels(const QStringList &ids, const QString &teamId, const QString &accessToken, std::function<void ()> done) {
    if (ids.isEmpty() || accessToken.isEmpty()) {
        done();
        return;
    }
    SlackAPIClient::shared().channel(accessToken, ids.first(), [=](QJsonObject channel, QString error) {
        if (error.isEmpty()) {
            updateChannel(channel, teamId);
        } else {
            qDebug() << "TootRain: could not look up channel" << ids.first() << "of" << teamId << error;
        }
        lookUpChannels(ids.mid(1), teamId, accessToken, done);
    });
}

void SlackInfoCache::lookUpUserGroups(const QString &teamId, const QString &accessToken, std::function<void ()> done) {
    if (accessToken.isEmpty()) {
        done();
        return;
    }
    SlackAPIClient::shared().userGroups(accessToken, [=](QJsonArray groups, QString error) {
        // A token granted before the server asked for this scope, a plan with
        // no user groups, a rate limit: the message shows the id.
        if (error.isEmpty()) {
            updateUserGroups(groups, teamId);
        } else {
            qDebug() << "TootRain: could not list the user groups of" << teamId << error;
        }
        done();
    });
}

void SlackInfoCache::update(const QJsonArray &users, const QJsonArray &emoji, const QJsonArray &channels,
                            const QJsonArray &userGroups, const QString &teamId) {
    store(QJsonObject{
        {"teamId", teamId},
        {"updatedAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
        {"users", users},
        {"emoji", emoji},
        {"channels", channels},
        {"userGroups", userGroups},
    });
}

void SlackInfoCache::updateJoinedChannels(const QJsonArray &joined, const QString &teamId) {
    QSet<QString> joinedIds;
    for (const QJsonValue &channel : joined) joinedIds.insert(channel["id"].toString());
    QJsonArray channels = joined;
    for (const QJsonValue &channel : this->channels(teamId)) {
        if (joinedIds.contains(channel["id"].toString())) continue;
        QJsonObject left = channel.toObject();
        left["isMember"] = false;
        channels.append(left);
    }
    storeOver(teamId, "channels", channels);
}

void SlackInfoCache::updateChannel(const QJsonObject &channel, const QString &teamId) {
    storeOver(teamId, "channels", replacingById(channels(teamId), channel));
}

void SlackInfoCache::updateUser(const QJsonObject &user, const QString &teamId) {
    storeOver(teamId, "users", replacingById(index(teamId).snapshot["users"].toArray(), user));
}

void SlackInfoCache::updateUserGroups(const QJsonArray &userGroups, const QString &teamId) {
    storeOver(teamId, "userGroups", userGroups);
}

void SlackInfoCache::removeCache(const QString &teamId) {
    indexes.remove(teamId);
    QFile::remove(filePath(teamId));
}

SlackInfoCache::Index SlackInfoCache::makeIndex(const QJsonObject &snapshot) {
    Index index;
    index.snapshot = snapshot;
    for (const QJsonValue &user : snapshot["users"].toArray()) index.users.insert(user["id"].toString(), user.toObject());
    for (const QJsonValue &emoji : snapshot["emoji"].toArray()) index.emoji.insert(emoji["name"].toString(), QUrl(emoji["url"].toString()));
    for (const QJsonValue &channel : snapshot["channels"].toArray()) index.channels.insert(channel["id"].toString(), channel.toObject());
    for (const QJsonValue &group : snapshot["userGroups"].toArray()) index.userGroups.insert(group["id"].toString(), group.toObject());
    return index;
}

const SlackInfoCache::Index &SlackInfoCache::index(const QString &teamId) {
    auto found = indexes.constFind(teamId);
    if (found != indexes.constEnd()) return *found;
    // The copy on disk, the first time anything asks about this workspace.
    QFile file(filePath(teamId));
    QJsonObject snapshot;
    if (file.open(QIODevice::ReadOnly)) snapshot = QJsonDocument::fromJson(file.readAll()).object();
    return *indexes.insert(teamId, makeIndex(snapshot));
}

void SlackInfoCache::store(const QJsonObject &snapshot) {
    QString teamId = snapshot["teamId"].toString();
    // Looked up from memory from now on, whether or not the disk takes it.
    indexes.insert(teamId, makeIndex(snapshot));
    QString path = filePath(teamId);
    QDir().mkpath(QFileInfo(path).path());
    // Written beside the old copy and swapped in, so a write that is cut short
    // leaves the old one rather than half of the new one.
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)
        || file.write(QJsonDocument(snapshot).toJson(QJsonDocument::Compact)) < 0
        || !file.commit()) {
        qDebug() << "TootRain: could not write the Slack cache for" << teamId << file.errorString();
    }
}

void SlackInfoCache::storeOver(const QString &teamId, const QString &key, const QJsonArray &value) {
    QJsonObject snapshot = index(teamId).snapshot;
    snapshot["teamId"] = teamId;
    snapshot[key] = value;
    store(snapshot);
}

QJsonArray SlackInfoCache::replacingById(const QJsonArray &entries, const QJsonObject &entry) {
    QJsonArray result;
    for (const QJsonValue &existing : entries) {
        if (existing["id"] != entry["id"]) result.append(existing);
    }
    result.append(entry);
    return result;
}

// The cache directory, not the settings: every byte of this can be fetched
// from Slack again, so the system is welcome to throw it away whenever it
// wants the space back.
QString SlackInfoCache::filePath(const QString &teamId) {
    // Percent-encoded, so an id can only ever name a file inside the directory.
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
        + "/SlackCache/" + QString::fromLatin1(QUrl::toPercentEncoding(teamId)) + ".json";
}
