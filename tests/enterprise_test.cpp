#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>
#include <QWebSocketServer>

#include "../src/enterprise/centrifugoclient.h"
#include "../src/enterprise/slackapiclient.h"
#include "../src/enterprise/slackinfocache.h"
#include "../src/enterprise/slackmessagetext.h"
#include "../src/enterprise/tootrainprotocol.h"

using TootRainProtocol::SlackMessage;

// The parts of the TootRain server integration that can be checked without a
// server: what the Centrifugo client says and does on its socket, what is read
// out of what the server sends, how a Slack message is put on screen, and what
// the workspace cache keeps.
class EnterpriseTest : public QObject
{
    Q_OBJECT

private:
    // One workspace with nothing cached, where an id is named by the message's
    // own label or left as the id, and one whose people, groups, channels and
    // emoji are cached as lookups and a refresh leave them.
    const QString teamId = "T-TOOTRAIN-TESTS";
    const QString cachedTeamId = "T-TOOTRAIN-TESTS-CACHED";

    static QJsonObject parse(const QString &message) {
        return QJsonDocument::fromJson(message.toUtf8()).object();
    }
    // JSON written with single quotes, which keeps it readable here as a plain
    // string: moc cannot read a raw string literal with quotes in it.
    static QString sq(const char *json) {
        return QString::fromUtf8(json).replace('\'', '"');
    }
    static QString json(const QJsonObject &object) {
        return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
    }

    SlackMessage message(const QString &text, const QString &team) {
        SlackMessage message;
        message.text = text;
        message.teamId = team;
        return message;
    }

    // What a message reads as, with each emoji's image as `[url]`.
    QString shown(const SlackMessage &message) {
        QString shown;
        for (const SlackMessageText::Piece &piece : SlackMessageText::render(message)) {
            shown += piece.emoji.isEmpty() ? piece.text : "[" + piece.emoji.toString() + "]";
        }
        return shown;
    }

private slots:
    void initTestCase() {
        // A cache of its own, not the user's.
        QStandardPaths::setTestModeEnabled(true);
        SlackInfoCache &cache = SlackInfoCache::shared();
        cache.removeCache(cachedTeamId);
        cache.updateUser(QJsonObject{{"id", "U1"}, {"name", "alice"}, {"realName", "Alice Liddell"}, {"displayName", "Alice"},
                                     {"avatarURL", "https://avatars.example/alice.png"}}, cachedTeamId);
        cache.updateUser(QJsonObject{{"id", "U2"}, {"name", "bob"}, {"realName", "Bob Builder"}}, cachedTeamId);
        cache.updateChannel(QJsonObject{{"id", "C1"}, {"name", "general"}, {"isPrivate", false}, {"isMember", true}}, cachedTeamId);
        cache.updateUserGroups(QJsonArray{QJsonObject{{"id", "S1"}, {"name", "Developers"}, {"handle", "devs"}},
                                          QJsonObject{{"id", "S2"}, {"name", "Design"}}}, cachedTeamId);
        // A refresh brings the emoji around what lookups cached.
        cache.update(QJsonArray{QJsonObject{{"id", "U1"}, {"name", "alice"}, {"realName", "Alice Liddell"}, {"displayName", "Alice"}},
                                QJsonObject{{"id", "U2"}, {"name", "bob"}, {"realName", "Bob Builder"}}},
                     QJsonArray{QJsonObject{{"name", "parrot"}, {"url", "https://emoji.example/parrot.gif"}}},
                     cache.channels(cachedTeamId), QJsonArray{QJsonObject{{"id", "S1"}, {"name", "Developers"}, {"handle", "devs"}},
                                                              QJsonObject{{"id", "S2"}, {"name", "Design"}}},
                     cachedTeamId);
    }

    void cleanupTestCase() {
        SlackInfoCache::shared().removeCache(cachedTeamId);
        SlackInfoCache::shared().removeCache("T-TOOTRAIN-TESTS-JOINED");
    }

    // As Slack shows them: a person by the name they chose, or else their real
    // name, and a group by its handle, or else its title. A label Slack sent
    // beats the cache.
    void mentionsNamedFromTheCache() {
        QCOMPARE(shown(message("hi <@U1> and <@U2>", cachedTeamId)), QString("hi @Alice and @Bob Builder"));
        QCOMPARE(shown(message("<!subteam^S1> <!subteam^S2>", cachedTeamId)), QString("@devs @Design"));
        QCOMPARE(shown(message("<#C1>", cachedTeamId)), QString("#general"));
        QCOMPARE(shown(message("<#C1|old-name> <!subteam^S1|@team>", cachedTeamId)), QString("#old-name @team"));
    }

    void mentions() {
        QCOMPARE(shown(message("hi <@U1>", teamId)), QString("hi @U1"));
        QCOMPARE(shown(message("<#C1|general> <#C2>", teamId)), QString("#general #C2"));
        QCOMPARE(shown(message("<!subteam^S1|@devs> <!subteam^S2>", teamId)), QString("@devs @S2"));
        QCOMPARE(shown(message("<!here> <!channel|@channel> <!everyone>", teamId)), QString("@here @channel @everyone"));
    }

    // A link reads as its label, or else its address, a mail one without the
    // scheme; Slack's escaping is undone, and a `<` the person typed stays.
    void linksAndEscaping() {
        QCOMPARE(shown(message("see <https://example.com|the site>", teamId)), QString("see the site"));
        QCOMPARE(shown(message("<https://a.example/?x=1&amp;y=2>", teamId)), QString("https://a.example/?x=1&y=2"));
        QCOMPARE(shown(message("<mailto:a@example.com>", teamId)), QString("a@example.com"));
        QCOMPARE(shown(message("1 &lt; 2 &amp;&amp; 3 &gt; 2 <oops", teamId)), QString("1 < 2 && 3 > 2 <oops"));
        QCOMPARE(shown(message("&amp;lt;", teamId)), QString("&lt;"));
    }

    void dateShowsItsFallback() {
        QCOMPARE(shown(message("<!date^1392734382^{date} at {time}|Feb 18th, 2014 at 6:39 AM>", teamId)),
                 QString("Feb 18th, 2014 at 6:39 AM"));
        QCOMPARE(shown(message("<!date^1392734382^{date}>", teamId)), QString(""));
    }

    // The workspace's own emoji is an image; Slack's standard ones are not in
    // what emoji.list answers with, and a skin tone has no image of its own.
    void emoji() {
        QCOMPARE(shown(message("so :parrot:", cachedTeamId)), QString("so [https://emoji.example/parrot.gif]"));
        QCOMPARE(shown(message(":parrot::skin-tone-2:!", cachedTeamId)), QString("[https://emoji.example/parrot.gif]!"));
        QCOMPARE(shown(message(":smile::skin-tone-2: at 10:30:45", teamId)), QString(":smile: at 10:30:45"));
    }

    // What the message's blocks say an emoji is beats the cache: an image from
    // another organisation in a shared channel, or a standard emoji's
    // character, its skin tone already in it.
    void emojiFromTheBlocks() {
        SlackMessage withBlocks = message(":parrot: :their-parrot: :wave::skin-tone-3: :smile:", cachedTeamId);
        withBlocks.emojiUrls = {{"their-parrot", QUrl("https://emoji.example/theirs.gif")},
                                {"parrot", QUrl("https://emoji.example/blocks.gif")}};
        withBlocks.emojiUnicode = {{"wave", QString::fromUtf8("👋🏽")}};
        QCOMPARE(shown(withBlocks), QString::fromUtf8("[https://emoji.example/blocks.gif] [https://emoji.example/theirs.gif] 👋🏽 :smile:"));
    }

    // Names that came with the message beat the cache, and Slack's own label
    // beats both.
    void namesFromTheMessage() {
        SlackMessage named = message("<#C1> <#C2|> <#C3|label> <@U1> <@U2|bobby> <!subteam^S1> <!subteam^S3|@ops>", cachedTeamId);
        named.channelNames = {{"C1", "sent"}, {"C2", "two"}, {"C3", "x"}};
        named.userNames = {{"U1", "sent"}, {"U2", "x"}};
        named.userGroupNames = {{"S1", "sent"}, {"S3", "x"}};
        QCOMPARE(shown(named), QString("#sent #two #label @sent @bobby @sent @ops"));
    }

    // Only what nothing can name is worth holding the message back for, and
    // once however often it is mentioned. The author counts, first, unless
    // something names them.
    void idsToLookUp() {
        SlackMessage channels = message("<#C1> <#C2|> <#C3|named> <#C4> <#C5> <#C5|> <@U1> <#> a < b <https://x.example>", cachedTeamId);
        channels.channelNames = {{"C4", "sent"}};
        QCOMPARE(SlackMessageText::channelIdsToLookUp(channels), QStringList({"C2", "C5"}));

        SlackMessage people = message("<@U1> <@U5> <@U6|named> <@U7> <@U5>", cachedTeamId);
        people.userId = "U9";
        people.userNames = {{"U7", "sent"}};
        QCOMPARE(SlackMessageText::userIdsToLookUp(people), QStringList({"U9", "U5"}));
        SlackMessage selfMention = message("<@U5>", cachedTeamId);
        selfMention.userId = "U5";
        QCOMPARE(SlackMessageText::userIdsToLookUp(selfMention), QStringList({"U5"}));
        SlackMessage known = message("hi", cachedTeamId);
        known.userId = "U1";
        QCOMPARE(SlackMessageText::userIdsToLookUp(known), QStringList());
        QCOMPARE(SlackMessageText::userIdsToLookUp(message("hi", teamId)), QStringList());

        SlackMessage groups = message("<!subteam^S1> <!subteam^S5> <!subteam^S6|@named> <!subteam^S7> <!subteam^S5> <!here> <@S8>", cachedTeamId);
        groups.userGroupNames = {{"S7", "sent"}};
        QCOMPARE(SlackMessageText::userGroupIdsToLookUp(groups), QStringList({"S5"}));
    }

    // The channel picker's list of joined channels as it lands in the cache:
    // the rest are kept, as not joined, for the names a message can mention
    // them by.
    void joinedChannelsKeepTheRestAsNotJoined() {
        SlackInfoCache &cache = SlackInfoCache::shared();
        const QString team = "T-TOOTRAIN-TESTS-JOINED";
        cache.removeCache(team);
        auto channel = [](const QString &id, const QString &name, bool isPrivate, bool isMember) {
            return QJsonObject{{"id", id}, {"name", name}, {"isPrivate", isPrivate}, {"isMember", isMember}};
        };
        cache.update(QJsonArray(), QJsonArray(),
                     QJsonArray{channel("C1", "general", false, true), channel("C2", "random", false, false),
                                channel("C3", "left", true, true)},
                     QJsonArray(), team);
        cache.updateJoinedChannels(QJsonArray{channel("C1", "general", false, true), channel("C2", "random-renamed", false, true),
                                              channel("C4", "new", false, true)}, team);
        QCOMPARE(cache.channels(team).size(), 4);
        QCOMPARE(cache.channel("C2", team), channel("C2", "random-renamed", false, true));
        QCOMPARE(cache.channel("C3", team), channel("C3", "left", true, false));
        // A lookup replaces the one it names, and nothing else.
        cache.updateChannel(channel("C3", "renamed", true, false), team);
        QCOMPARE(cache.channel("C3", team)["name"].toString(), QString("renamed"));
        QCOMPARE(cache.channels(team).size(), 4);
        // User groups arrive all at once and replace what was cached.
        cache.updateUserGroups(QJsonArray{QJsonObject{{"id", "S1"}, {"name", "Old"}}}, team);
        cache.updateUserGroups(QJsonArray{QJsonObject{{"id", "S2"}, {"name", "Devs"}, {"handle", "devs"}}}, team);
        QVERIFY(cache.userGroup("S1", team).isEmpty());
        QCOMPARE(cache.userGroup("S2", team)["handle"].toString(), QString("devs"));
        // And everything survives being read back from disk.
        cache.removeCache("nothing");
        QCOMPARE(cache.channel("C1", team)["name"].toString(), QString("general"));
    }

    // In the shapes Tootrain.Centrifugo.Event and Message build.
    void events() {
        auto event = [](const QString &json) { return TootRainProtocol::event(parse(json)); };
        auto removed = event(sq("{'type':'event','event':'slack:membership_removed','slack':{'team_id':'T1','channel_id':'C1'}}"));
        QVERIFY(removed);
        QCOMPARE(removed->kind, TootRainProtocol::Event::SlackMembershipRemoved);
        QCOMPARE(removed->teamId, QString("T1"));
        QCOMPARE(removed->channelId, QString("C1"));
        auto linkage = event(sq("{'type':'event','event':'linkage_removed','linkage_id':42}"));
        QVERIFY(linkage);
        QCOMPARE(linkage->kind, TootRainProtocol::Event::LinkageRemoved);
        QCOMPARE(linkage->linkageId, 42);
        auto session = event(sq("{'type':'event','event':'session_removed'}"));
        QVERIFY(session);
        QCOMPARE(session->kind, TootRainProtocol::Event::SessionRemoved);
        // Each of these costs one payload, never the connection.
        QVERIFY(!event(sq("{'type':'event','event':'slack:membership_removed','slack':{'team_id':'T1'}}")));
        QVERIFY(!event(sq("{'type':'event','event':'slack:membership_removed'}")));
        QVERIFY(!event(sq("{'type':'event','event':'linkage_removed'}")));
        QVERIFY(!event(sq("{'type':'event','event':'linkage_removed','linkage_id':'42'}")));
        QVERIFY(!event(sq("{'type':'event','event':'something_new'}")));
        QVERIFY(!event(sq("{'type':'event'}")));
        QVERIFY(!event(sq("{'type':'something_new'}")));
        QVERIFY(!event("not json"));
    }

    void slackMessages() {
        auto read = [](const QString &json) { return TootRainProtocol::slackMessage(parse(json)); };
        auto plain = read(sq("{'type':'message','provider':'slack','text':'hi <@U1>','slack':{'ts':'1793330594.626479','user':'U1','channel_id':'C1','team_id':'T1','client_msg_id':'9c145303'}}"));
        QVERIFY(plain);
        QCOMPARE(plain->text, QString("hi <@U1>"));
        QCOMPARE(plain->ts, QString("1793330594.626479"));
        QCOMPARE(plain->userId, QString("U1"));
        QCOMPARE(plain->channelId, QString("C1"));
        QCOMPARE(plain->teamId, QString("T1"));
        QVERIFY(plain->userNames.isEmpty() && plain->emojiUrls.isEmpty() && plain->userAvatars.isEmpty());

        // The server sends every key, as null when Slack had nothing for it.
        auto nobody = read(sq("{'type':'message','provider':'slack','text':'x','slack':{'ts':'1.2','user':null,'channel_id':'C1','team_id':'T1','client_msg_id':null}}"));
        QVERIFY(nobody);
        QVERIFY(nobody->userId.isEmpty());

        // What the server read out of Slack's event. Anything that is not a
        // string, or not a web address, is dropped rather than the message.
        auto carried = read(sq("{'type':'message','provider':'slack','text':':wave: :p:','slack':{'ts':'1.2','user':'U1','channel_id':'C1','team_id':'T1','user_names':{'U1':'Alice','U2':null},'user_avatars':{'U1':'https://a.example/alice.png','U2':3,'U3':'file:///etc/passwd'},'emoji_urls':{'p':'https://e.example/p.gif','q':null},'emoji_unicode':{'wave':'👋'},'channel_names':{'C2':'general','C3':7},'user_group_names':{'S1':'devs'}}}"));
        QVERIFY(carried);
        QCOMPARE(carried->userNames, (QHash<QString, QString>{{"U1", "Alice"}}));
        QCOMPARE(carried->userAvatars, (QHash<QString, QUrl>{{"U1", QUrl("https://a.example/alice.png")}}));
        QCOMPARE(carried->emojiUrls, (QHash<QString, QUrl>{{"p", QUrl("https://e.example/p.gif")}}));
        QCOMPARE(carried->emojiUnicode, (QHash<QString, QString>{{"wave", QString::fromUtf8("👋")}}));
        QCOMPARE(carried->channelNames, (QHash<QString, QString>{{"C2", "general"}}));
        QCOMPARE(carried->userGroupNames, (QHash<QString, QString>{{"S1", "devs"}}));

        QVERIFY(!read(sq("{'type':'message','provider':'slack','text':'x','slack':{'ts':'1.2','user':'U1','channel_id':null,'team_id':'T1'}}")));
        QVERIFY(!read(sq("{'type':'message','provider':'other','text':'x','other':{}}")));
        QVERIFY(!read(sq("{'type':'event','event':'session_removed'}")));
    }

    // Linkage 1 asked for C1, C2 and C3 and left C4 out. C1 was granted, Slack
    // could not be reached for C2, the user is not in C3, and Centrifugo
    // refused to unsubscribe C4, so its row is back in `memberships`.
    void upstreamErrorLeavesThePairAsAsked() {
        QJsonObject update = parse(sq("{'memberships': [ {'linkage_id': 1, 'team_id': 'T1', 'channel_id': 'C1', 'name': 'general', 'channel': 'slack/T1/channels/C1'}, {'linkage_id': 1, 'team_id': 'T1', 'channel_id': 'C4', 'name': 'random', 'channel': 'slack/T1/channels/C4'}, {'linkage_id': 2, 'team_id': 'T1', 'channel_id': 'C5', 'name': 'other', 'channel': 'slack/T1/channels/C5'}], 'added': [], 'removed': [], 'rejected': [ {'linkage_id': 1, 'channel_id': 'C2', 'error': 'upstream_error'}, {'linkage_id': 1, 'channel_id': 'C3', 'error': 'not_a_member'}, {'linkage_id': 1, 'channel_id': 'C4', 'error': 'upstream_error'}]}"));
        QVariantMap asked{{"C1", "general"}, {"C2", "dev"}, {"C3", "secret"}};
        QCOMPARE(TootRainProtocol::channelsToKeep(update, 1, asked), (QVariantMap{{"C1", "general"}, {"C2", "dev"}}));
    }

    // Channels refused for the same reason are told as one, in the order the
    // reasons first come up, with the help page the server sent for it. Only a
    // web address is a help page.
    void rejectionsAreGroupedByReason() {
        QJsonArray rejected = QJsonDocument::fromJson(sq("[ {'linkage_id': 1, 'channel_id': 'C1', 'error': 'bot_not_in_channel', 'help_url': 'https://example.com/docs/show_messages#add-bot'}, {'linkage_id': 1, 'channel_id': 'C2', 'error': 'not_a_member'}, {'linkage_id': 1, 'channel_id': 'C3', 'error': 'bot_not_in_channel', 'help_url': 'https://example.com/docs/show_messages#add-bot'}, {'linkage_id': 1, 'channel_id': 'C4', 'error': 'slack_error', 'detail': 'missing_scope', 'help_url': 'javascript:alert(1)'}, {'linkage_id': 1, 'channel_id': 'C5', 'error': 'slack_error', 'detail': 'ratelimited'}, {'linkage_id': 1, 'channel_id': 'C6', 'error': 'not_a_member'}]").toUtf8()).array();
        auto groups = TootRainProtocol::groupedRejections(rejected);
        QCOMPARE(groups.size(), 4);
        QCOMPARE(groups[0].code, QString("bot_not_in_channel"));
        QCOMPARE(groups[0].channelIds, QStringList({"C1", "C3"}));
        QCOMPARE(groups[0].helpUrl, QUrl("https://example.com/docs/show_messages#add-bot"));
        QCOMPARE(groups[1].channelIds, QStringList({"C2", "C6"}));
        QCOMPARE(groups[2].detail, QString("missing_scope"));
        QVERIFY(groups[2].helpUrl.isEmpty());
        QCOMPARE(groups[3].channelIds, QStringList({"C5"}));
    }

    void emojiAliasesAreFollowed() {
        QJsonArray resolved = SlackAPIClient::resolveEmojiAliases(QJsonObject{
            {"party", "https://emoji.example/party.png"},
            {"fiesta", "alias:party"},
            {"fete", "alias:fiesta"},
            {"lost", "alias:nothing"},
            {"round", "alias:around"},
            {"around", "alias:round"},
        });
        QMap<QString, QString> urls;
        for (const QJsonValue &emoji : resolved) {
            urls[emoji["name"].toString()] = emoji["url"].toString();
        }
        QCOMPARE(urls.keys(), QStringList({"fete", "fiesta", "party"}));
        QCOMPARE(urls["fete"], QString("https://emoji.example/party.png"));
    }

    void terminalCodesAreTheOnesThatSayDoNotComeBack() {
        QVERIFY(CentrifugoClient::isTerminal(3500));
        QVERIFY(CentrifugoClient::isTerminal(4501));
        QVERIFY(!CentrifugoClient::isTerminal(3000));
        QVERIFY(!CentrifugoClient::isTerminal(4001));
        QVERIFY(!CentrifugoClient::isTerminal(1006));
    }

    // One connection from its first command to the server sending it away: the
    // headers and the connect command, a publication, a ping answered, a
    // reconnect that asks for what was missed, and a refusal that ends it.
    void centrifugoConnection() {
        QWebSocketServer server("centrifugo", QWebSocketServer::NonSecureMode);
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QSignalSpy connections(&server, &QWebSocketServer::newConnection);

        CentrifugoClient client("TootRain-qt", "1.2.3");
        QSignalSpy connected(&client, &CentrifugoClient::connected);
        QSignalSpy connecting(&client, &CentrifugoClient::connecting);
        QSignalSpy disconnected(&client, &CentrifugoClient::disconnected);
        QSignalSpy subscribed(&client, &CentrifugoClient::subscribed);
        QSignalSpy unsubscribed(&client, &CentrifugoClient::unsubscribed);
        QSignalSpy publications(&client, &CentrifugoClient::publication);

        QUrl endpoint = server.serverUrl();
        endpoint.setPath("/connection/websocket");
        client.connectToServer(endpoint, {{"Authorization", "Bearer secret"}});

        // The first connection.
        QVERIFY(connections.wait());
        QWebSocket *socket = server.nextPendingConnection();
        QCOMPARE(socket->request().rawHeader("Authorization"), QByteArray("Bearer secret"));
        QSignalSpy received(socket, &QWebSocket::textMessageReceived);
        QVERIFY(received.wait());
        QJsonObject command = parse(received.takeFirst()[0].toString());
        QCOMPARE(command["id"].toInt(), 1);
        QCOMPARE(command["connect"].toObject(), (QJsonObject{{"name", "TootRain-qt"}, {"version", "1.2.3"}}));

        socket->sendTextMessage(json(QJsonObject{{"id", 1}, {"connect", QJsonObject{
            {"client", "client-1"},
            {"ping", 25},
            {"pong", true},
            {"subs", QJsonObject{
                {"sessions/1", QJsonObject{}},
                {"slack/T1/channels/C1", QJsonObject{{"recoverable", true}, {"epoch", "abcd"}, {"offset", 3}}},
            }},
        }}}));
        QVERIFY(connected.wait());
        QCOMPARE(connected.takeFirst()[0].toString(), QString("client-1"));
        QCOMPARE(subscribed.count(), 2);

        // Two replies in one frame: a publication, and a channel the server
        // has added to the live connection.
        socket->sendTextMessage(
            json(QJsonObject{{"push", QJsonObject{{"channel", "slack/T1/channels/C1"}, {"pub", QJsonObject{{"offset", 4}, {"data", QJsonObject{{"text", "hello"}}}}}}}})
            + "\n"
            + json(QJsonObject{{"push", QJsonObject{{"channel", "slack/T1/channels/C2"}, {"subscribe", QJsonObject{{"recoverable", true}, {"epoch", "efgh"}}}}}}));
        QVERIFY(publications.wait());
        QCOMPARE(publications[0][0].toString(), QString("slack/T1/channels/C1"));
        QCOMPARE(publications[0][1].toJsonObject()["text"].toString(), QString("hello"));
        QCOMPARE(subscribed.count(), 3);

        // The server's ping is answered.
        socket->sendTextMessage("{}");
        QVERIFY(received.wait());
        QCOMPARE(received.takeFirst()[0].toString(), QString("{}"));

        // A code from the half that means come back: the client reconnects,
        // and says where each channel had got to.
        socket->close(QWebSocketProtocol::CloseCode(3001), "shutdown");
        QVERIFY(connecting.wait());
        QCOMPARE(connecting[0][0].toInt(), 3001);
        QVERIFY(connections.wait());
        socket = server.nextPendingConnection();
        QSignalSpy receivedAgain(socket, &QWebSocket::textMessageReceived);
        QVERIFY(receivedAgain.wait());
        QJsonObject subs = parse(receivedAgain.takeFirst()[0].toString())["connect"].toObject()["subs"].toObject();
        QCOMPARE(subs, (QJsonObject{
            {"slack/T1/channels/C1", QJsonObject{{"recover", true}, {"epoch", "abcd"}, {"offset", 4}}},
            {"slack/T1/channels/C2", QJsonObject{{"recover", true}, {"epoch", "efgh"}}},
        }));

        // The new connection has one channel fewer, and what the other missed.
        socket->sendTextMessage(json(QJsonObject{{"id", 1}, {"connect", QJsonObject{
            {"client", "client-2"},
            {"subs", QJsonObject{
                {"slack/T1/channels/C1", QJsonObject{
                    {"recoverable", true}, {"epoch", "abcd"}, {"offset", 5},
                    {"publications", QJsonArray{QJsonObject{{"offset", 5}, {"data", QJsonObject{{"text", "missed"}}}}}},
                }},
            }},
        }}}));
        QVERIFY(connected.wait());
        QCOMPARE(unsubscribed.count(), 1);
        QCOMPARE(unsubscribed[0][0].toString(), QString("slack/T1/channels/C2"));
        QCOMPARE(publications.count(), 2);
        QCOMPARE(publications[1][1].toJsonObject()["text"].toString(), QString("missed"));

        // The server's own code for a session it does not know: the client
        // gives up, and does not come back.
        socket->close(QWebSocketProtocol::CloseCode(4501), "unauthorized");
        QVERIFY(disconnected.wait());
        QCOMPARE(disconnected[0][0].toInt(), 4501);
        QCOMPARE(disconnected[0][1].toString(), QString("unauthorized"));
        QVERIFY(!connections.wait(1500));
    }
};

QTEST_GUILESS_MAIN(EnterpriseTest)
#include "enterprise_test.moc"
