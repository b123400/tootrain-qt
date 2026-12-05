#include "slackmessagetext.h"

#include "slackapiclient.h"
#include "slackinfocache.h"

using TootRainProtocol::SlackMessage;

// The three characters Slack escapes, put back. The ampersand goes last:
// undoing it first would turn `&amp;lt;` into a `<` that nobody wrote.
static QString unescaped(QString text) {
    return text.replace("&lt;", "<").replace("&gt;", ">").replace("&amp;", "&");
}

// What stands between a `<` at `start` and the next `>`, when that can only be
// Slack's own. A `<` the person typed arrives as `&lt;`, so one that never
// closes, closes on nothing, or holds another `<` was theirs after all. `end`
// is where the text goes on after it.
static bool entityAt(const QString &text, qsizetype start, QString *inside, qsizetype *end) {
    qsizetype close = text.indexOf('>', start);
    if (close < 0) return false;
    QString between = text.mid(start + 1, close - start - 1);
    if (between.isEmpty() || between.contains('<')) return false;
    *inside = between;
    *end = close + 1;
    return true;
}

// `thing|label`, where everything after the first bar is the label: a date's
// own `^` fields come before it. An empty label is none.
static void splitLabel(const QString &inside, QString *spec, QString *label) {
    qsizetype bar = inside.indexOf('|');
    *spec = bar < 0 ? inside : inside.left(bar);
    *label = bar < 0 ? QString() : inside.mid(bar + 1);
}

// Slack's own labels sometimes carry the sigil already: `<!here|@here>` does,
// `<#C1|general>` does not.
static QString mention(const QString &sigil, const QString &name) {
    QString plain = unescaped(name);
    return plain.startsWith(sigil) ? plain : sigil + plain;
}

static QString firstOf(std::initializer_list<QString> names) {
    for (const QString &name : names) {
        if (!name.isEmpty()) return name;
    }
    return QString();
}

static QString entityText(const QString &inside, const SlackMessage &message) {
    QString spec, label;
    splitLabel(inside, &spec, &label);
    SlackInfoCache &cache = SlackInfoCache::shared();
    if (spec.startsWith('@')) {
        QString id = spec.mid(1);
        QString cached = SlackAPIClient::preferredName(cache.user(id, message.teamId));
        return mention("@", firstOf({label, message.userNames.value(id), cached, id}));
    }
    if (spec.startsWith('#')) {
        QString id = spec.mid(1);
        QString cached = cache.channel(id, message.teamId)["name"].toString();
        return mention("#", firstOf({label, message.channelNames.value(id), cached, id}));
    }
    if (spec.startsWith("!subteam^")) {
        QString id = spec.mid(9);
        QJsonObject group = cache.userGroup(id, message.teamId);
        return mention("@", firstOf({label, message.userGroupNames.value(id), group["handle"].toString(),
                                     group["name"].toString(), id}));
    }
    // shortcut: a date reads as the fallback Slack requires, in the writer's
    // time zone and words; format its `^` fields if dates from bots matter.
    if (spec.startsWith("!date^")) return unescaped(label);
    // @here, @channel, @everyone, and whatever else Slack comes to send.
    if (spec.startsWith('!')) return mention("@", firstOf({label, spec.mid(1)}));
    // A link reads as the label Slack sent, or else the address itself, a mail
    // or telephone one without the scheme, the way Slack shows those.
    if (!label.isEmpty()) return unescaped(label);
    QString address = unescaped(spec);
    for (const QString &scheme : {QStringLiteral("mailto:"), QStringLiteral("tel:")}) {
        if (address.startsWith(scheme)) return address.mid(scheme.size());
    }
    return address;
}

static bool isEmojiNameCharacter(QChar c) {
    return c.isLetterOrNumber() || QStringLiteral("_+-'’").contains(c);
}

QList<SlackMessageText::Piece> SlackMessageText::render(const SlackMessage &message) {
    const QString &text = message.text;
    QList<Piece> pieces;
    // Text read and not yet written out, with Slack's escaping still in it.
    QString pending;
    auto addText = [&](const QString &words) {
        if (words.isEmpty()) return;
        if (!pieces.isEmpty() && pieces.last().emoji.isEmpty()) {
            pieces.last().text += words;
        } else {
            pieces.append(Piece{words, QUrl()});
        }
    };
    auto flush = [&]() {
        addText(unescaped(pending));
        pending.clear();
    };

    qsizetype i = 0;
    while (i < text.size()) {
        QChar c = text[i];
        if (c == '<') {
            QString inside;
            qsizetype end;
            flush();
            if (entityAt(text, i, &inside, &end)) {
                addText(entityText(inside, message));
                i = end;
            } else {
                addText("<");
                i++;
            }
            continue;
        }
        if (c == ':') {
            // `:emoji_name:`, at most 100 characters of a name.
            qsizetype close = i + 1;
            while (close < text.size() && close - i - 1 < 100 && isEmojiNameCharacter(text[close])) close++;
            if (close < text.size() && text[close] == ':') {
                QString name = text.mid(i + 1, close - i - 1);
                QUrl image = message.emojiUrls.value(name);
                if (image.isEmpty()) image = SlackInfoCache::shared().emojiUrl(name, message.teamId);
                // A skin tone arrives as its own shortcode after the emoji it
                // belongs to, `:wave::skin-tone-3:`; the blocks' character has
                // it already, and an image has none.
                bool isSkinTone = name.startsWith("skin-tone-") && name.size() == 11;
                if (isSkinTone || (message.emojiUrls.value(name).isEmpty() && message.emojiUnicode.contains(name))) {
                    flush();
                    if (!isSkinTone) addText(message.emojiUnicode.value(name));
                    i = close + 1;
                    continue;
                }
                if (!image.isEmpty()) {
                    flush();
                    pieces.append(Piece{QString(), image});
                    i = close + 1;
                    continue;
                }
            }
        }
        pending.append(c);
        i++;
    }
    flush();
    return pieces;
}

// Every id `text` mentions after `prefix` and with no label, once each.
static QStringList unlabeledMentions(const QString &text, const QString &prefix) {
    QStringList ids;
    qsizetype i = 0;
    while ((i = text.indexOf('<', i)) >= 0) {
        QString inside, spec, label;
        qsizetype end;
        if (!entityAt(text, i, &inside, &end)) {
            i++;
            continue;
        }
        i = end;
        splitLabel(inside, &spec, &label);
        if (!spec.startsWith(prefix) || !label.isEmpty()) continue;
        QString id = spec.mid(prefix.size());
        if (!id.isEmpty() && !ids.contains(id)) ids.append(id);
    }
    return ids;
}

QStringList SlackMessageText::userIdsToLookUp(const SlackMessage &message) {
    QStringList ids = unlabeledMentions(message.text, "@");
    if (!message.userId.isEmpty() && !ids.contains(message.userId)) ids.prepend(message.userId);
    QStringList unknown;
    for (const QString &id : ids) {
        if (!message.userNames.contains(id) && SlackInfoCache::shared().user(id, message.teamId).isEmpty()) unknown.append(id);
    }
    return unknown;
}

QStringList SlackMessageText::channelIdsToLookUp(const SlackMessage &message) {
    QStringList unknown;
    for (const QString &id : unlabeledMentions(message.text, "#")) {
        if (!message.channelNames.contains(id) && SlackInfoCache::shared().channel(id, message.teamId).isEmpty()) unknown.append(id);
    }
    return unknown;
}

QStringList SlackMessageText::userGroupIdsToLookUp(const SlackMessage &message) {
    QStringList unknown;
    for (const QString &id : unlabeledMentions(message.text, "!subteam^")) {
        if (!message.userGroupNames.contains(id) && SlackInfoCache::shared().userGroup(id, message.teamId).isEmpty()) unknown.append(id);
    }
    return unknown;
}
