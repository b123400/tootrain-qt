#include "slackstatus.h"

#include <QRegularExpression>

#include "../imagemanager.h"
#include "../settingmanager.h"
#include "../urlemoji.h"
#include "slackinfocache.h"
#include "tootrainslackaccount.h"

SlackStatus::SlackStatus(const TootRainProtocol::SlackMessage &message, TootRainSlackAccount *account, QObject *parent)
    : Status{parent}
    , message(message)
    , accessToken(account->accessToken)
{
    render();
}

bool SlackStatus::isReady() {
    return SlackMessageText::userIdsToLookUp(message).isEmpty()
        && SlackMessageText::channelIdsToLookUp(message).isEmpty()
        && SlackMessageText::userGroupIdsToLookUp(message).isEmpty();
}

void SlackStatus::prepare(std::function<void ()> done) {
    SlackInfoCache &cache = SlackInfoCache::shared();
    QString teamId = message.teamId;
    cache.lookUpUsers(SlackMessageText::userIdsToLookUp(message), teamId, accessToken, [=, &cache]() {
        cache.lookUpChannels(SlackMessageText::channelIdsToLookUp(message), teamId, accessToken, [=, &cache]() {
            auto finish = [=]() {
                render();
                done();
            };
            // Slack has no asking about one group: this brings them all.
            if (SlackMessageText::userGroupIdsToLookUp(message).isEmpty()) {
                finish();
            } else {
                cache.lookUpUserGroups(teamId, accessToken, finish);
            }
        });
    });
}

void SlackStatus::render() {
    pieces = SlackMessageText::render(message);
    avatarUrl = QUrl();
    if (SettingManager::shared().showUserAvatar() && !message.userId.isEmpty()) {
        avatarUrl = message.userAvatars.value(message.userId);
        if (avatarUrl.isEmpty()) {
            avatarUrl = TootRainProtocol::webUrl(SlackInfoCache::shared().user(message.userId, message.teamId)["avatarURL"].toString());
        }
    }
}

QString SlackStatus::getText() {
    QString text;
    for (const SlackMessageText::Piece &piece : pieces) text += piece.text;
    return text;
}

QList<QUrl> SlackStatus::images() {
    QList<QUrl> urls;
    if (!avatarUrl.isEmpty()) urls.append(avatarUrl);
    for (const SlackMessageText::Piece &piece : pieces) {
        if (!piece.emoji.isEmpty()) urls.append(piece.emoji);
    }
    return urls;
}

bool SlackStatus::isEmojisReady() {
    for (const QUrl &url : images()) {
        if (!ImageManager::shared().isReady(url)) return false;
    }
    return true;
}

void SlackStatus::downloadEmojis() {
    for (const QUrl &url : images()) ImageManager::shared().download(url);
}

QList<RichTextComponent *> SlackStatus::richTextcomponents() {
    static QRegularExpression urlRegex("https?://\\S+");
    QList<RichTextComponent *> components;
    if (!avatarUrl.isEmpty()) {
        auto avatar = new RichTextComponent(this);
        avatar->emoji = new UrlEmoji(avatarUrl, avatar);
        components.append(avatar);
    }
    for (const SlackMessageText::Piece &piece : pieces) {
        auto component = new RichTextComponent(this);
        if (!piece.emoji.isEmpty()) {
            component->emoji = new UrlEmoji(piece.emoji, component);
        } else {
            component->text = piece.text;
            if (SettingManager::shared().hideUrl()) component->text.remove(urlRegex);
        }
        components.append(component);
    }
    return components;
}
