#include "tootrainprotocol.h"

#include <algorithm>

QJsonArray TootRainProtocol::ofLinkage(const QJsonArray &entries, int linkageId) {
    QJsonArray result;
    for (const QJsonValue &entry : entries) {
        if (entry["linkage_id"].toInt() == linkageId) result.append(entry);
    }
    return result;
}

QVariantMap TootRainProtocol::channelNames(const QJsonArray &memberships) {
    QVariantMap channels;
    for (const QJsonValue &membership : memberships) {
        QString channelId = membership["channel_id"].toString();
        QString name = membership["name"].toString();
        channels[channelId] = name.isEmpty() ? channelId : name;
    }
    return channels;
}

QVariantMap TootRainProtocol::channelsToKeep(const QJsonObject &update, int linkageId, const QVariantMap &asked) {
    QVariantMap channels = channelNames(ofLinkage(update["memberships"].toArray(), linkageId));
    for (const QJsonValue &rejection : ofLinkage(update["rejected"].toArray(), linkageId)) {
        if (rejection["error"].toString() != "upstream_error") continue;
        QString channelId = rejection["channel_id"].toString();
        if (asked.contains(channelId)) {
            channels[channelId] = asked[channelId];
        } else {
            channels.remove(channelId);
        }
    }
    return channels;
}

QList<TootRainProtocol::RejectionGroup> TootRainProtocol::groupedRejections(const QJsonArray &rejections) {
    QList<RejectionGroup> groups;
    for (const QJsonValue &rejection : rejections) {
        QString code = rejection["error"].toString();
        QString detail = rejection["detail"].toString();
        auto group = std::find_if(groups.begin(), groups.end(), [&](const RejectionGroup &group) {
            return group.code == code && group.detail == detail;
        });
        if (group == groups.end()) {
            groups.append(RejectionGroup{code, detail, {}, {}});
            group = groups.end() - 1;
        }
        group->channelIds.append(rejection["channel_id"].toString());
        if (group->helpUrl.isEmpty()) group->helpUrl = webUrl(rejection["help_url"].toString());
    }
    return groups;
}

QUrl TootRainProtocol::webUrl(const QString &string) {
    QUrl url(string, QUrl::StrictMode);
    QString scheme = url.scheme().toLower();
    if (!url.isValid() || url.host().isEmpty() || (scheme != "http" && scheme != "https")) return QUrl();
    return url;
}

// A map of strings by key. A value that is not a string, or not a web address
// where one is wanted, is dropped rather than costing the message.
static QHash<QString, QString> strings(const QJsonValue &value) {
    QHash<QString, QString> result;
    const QJsonObject object = value.toObject();
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (it.value().isString()) result.insert(it.key(), it.value().toString());
    }
    return result;
}

static QHash<QString, QUrl> webUrls(const QJsonValue &value) {
    QHash<QString, QUrl> result;
    const QHash<QString, QString> all = strings(value);
    for (auto it = all.constBegin(); it != all.constEnd(); ++it) {
        QUrl url = TootRainProtocol::webUrl(it.value());
        if (!url.isEmpty()) result.insert(it.key(), url);
    }
    return result;
}

std::optional<TootRainProtocol::SlackMessage> TootRainProtocol::slackMessage(const QJsonObject &payload) {
    if (payload["type"].toString() != "message" || payload["provider"].toString() != "slack") return std::nullopt;
    const QJsonValue slack = payload["slack"];
    SlackMessage message;
    message.text = payload["text"].toString();
    message.ts = slack["ts"].toString();
    message.channelId = slack["channel_id"].toString();
    message.teamId = slack["team_id"].toString();
    if (message.ts.isEmpty() || message.channelId.isEmpty() || message.teamId.isEmpty()) return std::nullopt;
    message.userId = slack["user"].toString();
    message.userNames = strings(slack["user_names"]);
    message.channelNames = strings(slack["channel_names"]);
    message.userGroupNames = strings(slack["user_group_names"]);
    message.userAvatars = webUrls(slack["user_avatars"]);
    message.emojiUrls = webUrls(slack["emoji_urls"]);
    message.emojiUnicode = strings(slack["emoji_unicode"]);
    return message;
}

std::optional<TootRainProtocol::Event> TootRainProtocol::event(const QJsonObject &payload) {
    if (payload["type"].toString() != "event") return std::nullopt;
    QString name = payload["event"].toString();
    if (name == "slack:membership_removed") {
        QString teamId = payload["slack"]["team_id"].toString();
        QString channelId = payload["slack"]["channel_id"].toString();
        if (teamId.isEmpty() || channelId.isEmpty()) return std::nullopt;
        return Event{Event::SlackMembershipRemoved, teamId, channelId, 0};
    }
    if (name == "linkage_removed") {
        // Always a number, as the server's own ids are everywhere else.
        if (!payload["linkage_id"].isDouble()) return std::nullopt;
        return Event{Event::LinkageRemoved, QString(), QString(), payload["linkage_id"].toInt()};
    }
    if (name == "session_removed") return Event{Event::SessionRemoved, QString(), QString(), 0};
    return std::nullopt;
}
