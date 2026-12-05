#ifndef SLACKMESSAGETEXT_H
#define SLACKMESSAGETEXT_H

#include <QList>
#include <QStringList>
#include <QUrl>

#include "tootrainprotocol.h"

// Turns the `text` of a Slack message into something to put on screen: Slack's
// mrkdwn in, plain text with the workspace's emoji out, and the names behind
// its ids from what came with the message or from `SlackInfoCache`. The marks
// bold and italic are written with stay as characters: taking them out would
// mangle `2*3` and `some_var_name`.
namespace SlackMessageText {

// A run of text, or one emoji's image.
struct Piece {
    QString text;
    QUrl emoji;
};

// Slack's own label in a mention beats everything, then what came with the
// message, then the cache, then the id itself. An emoji is the message's own
// image, then the standard emoji's character, then the workspace's own image;
// anything else stays as the colons and letters it came in as.
QList<Piece> render(const TootRainProtocol::SlackMessage &message);

// What the message is written by or mentions by id alone that nothing can name:
// no label from Slack, nothing that came with the message, and nothing cached.
// These are what has to be asked about before it goes up with their names in
// it. The author counts, first, unless something names them.
QStringList userIdsToLookUp(const TootRainProtocol::SlackMessage &message);
QStringList channelIdsToLookUp(const TootRainProtocol::SlackMessage &message);
QStringList userGroupIdsToLookUp(const TootRainProtocol::SlackMessage &message);

}

#endif // SLACKMESSAGETEXT_H
