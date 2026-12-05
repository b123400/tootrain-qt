#ifndef SLACKSTATUS_H
#define SLACKSTATUS_H

#include <functional>

#include "../status.h"
#include "slackmessagetext.h"
#include "tootrainprotocol.h"

class TootRainSlackAccount;

// One Slack message, as the status the rain knows how to show: the author's
// picture, when pictures are shown, and the message's words and emoji.
//
// An emoji's image is fetched before the status goes up, as the other services'
// are. A person, channel or user group nothing can name is different:
// `isReady()` says whether there is one, and `prepare()` looks them up and
// renders the message again before it is shown.
class SlackStatus : public Status
{
public:
    SlackStatus(const TootRainProtocol::SlackMessage &message, TootRainSlackAccount *account, QObject *parent = nullptr);

    // Whether everybody and everything the message names, its author included,
    // can be named without asking Slack.
    bool isReady();

    // Looks up what `isReady()` found missing, caches it, and renders the
    // message again with it. Whatever Slack will not name stays an id.
    void prepare(std::function<void ()> done);

    QString getText() override;
    bool isEmojisReady() override;
    void downloadEmojis() override;
    QList<RichTextComponent *> richTextcomponents() override;

private:
    void render();
    QList<QUrl> images();

    TootRainProtocol::SlackMessage message;
    QString accessToken;
    QList<SlackMessageText::Piece> pieces;
    // The author's picture, from the message or else the cache; empty when
    // pictures are not shown, or when nobody is behind the message.
    QUrl avatarUrl;
};

#endif // SLACKSTATUS_H
