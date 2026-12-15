// MenuBridge's lobby invites (docs/PROTOCOL.md 1.10.3 and 3.6, 2.0.18): the host's INVITE screen in the game, and the
// invite this player got, which their game shows with ACCEPT and DECLINE wherever it is. The server decides who can be
// invited (their game open, the lobby's game, nothing else online going on) and when an invite is over; this keeps
// what it said for ui.json's `invite` and sends what the player chose.
#include "MenuBridge.h"

#include <QDateTime>

#include <algorithm>

#include "AppPaths.h"
#include "MatchController.h"
#include "ServerClient.h"
#include "Style.h"

namespace {
QString s(const QJsonObject& o, const char* k) { return o.value(QLatin1String(k)).toString(); }
qint64 now() { return QDateTime::currentMSecsSinceEpoch(); }

QString plain(const QString& text) {
    QString out;
    out.reserve(text.size());
    for (const QChar c : text) out += (c.unicode() >= 0x20 && c.unicode() < 0x7F) ? c : QLatin1Char('?');
    return out;
}
}  // namespace

void MenuBridge::setupInvites() {
    // the list, every 3 s while the game's INVITE screen is up (a minute after its last invite_list)
    inviteListTimer_.setInterval(3000);
    connect(&inviteListTimer_, &QTimer::timeout, this, [this] {
        if (!inviteListWanted_.isValid() || inviteListWanted_.elapsed() > 60000 || lobby_.isEmpty()) {
            inviteListTimer_.stop();
            return;
        }
        if (server_->isLoggedIn()) server_->send({{QStringLiteral("type"), QStringLiteral("lobby_invitable")}});
    });
}

// the list asked for again at once while the game's INVITE screen is up: an answer changes it
void MenuBridge::refreshInvitable() {
    if (!inviteListWanted_.isValid() || inviteListWanted_.elapsed() > 60000 || lobby_.isEmpty()) return;
    if (server_->isLoggedIn()) server_->send({{QStringLiteral("type"), QStringLiteral("lobby_invitable")}});
    if (!inviteListTimer_.isActive()) inviteListTimer_.start();
}

// ui.json's invite: {list: {at, players: [{name, rank, badge, invited}]}, got: {id, from, rank, badge, lobby, koth,
// duel, left} or null}
QJsonObject MenuBridge::inviteJson() const {
    QJsonArray players;
    for (const auto& v : invitable_) {
        const QJsonObject p = v.toObject();
        players.append(QJsonObject{{QStringLiteral("name"), plain(s(p, "name"))},
                                   {QStringLiteral("rank"), plain(s(p, "title"))},
                                   {QStringLiteral("badge"), style::rankKey(s(p, "title"))},
                                   {QStringLiteral("invited"), p.value(QStringLiteral("invited")).toBool()}});
    }
    QJsonValue got = QJsonValue::Null;
    if (!invited_.isEmpty() && invitedUntilMs_ > now())
        got = QJsonObject{{QStringLiteral("id"), s(invited_, "invite")},
                          {QStringLiteral("from"), plain(s(invited_, "from"))},
                          {QStringLiteral("rank"), plain(s(invited_, "title"))},
                          {QStringLiteral("badge"), style::rankKey(s(invited_, "title"))},
                          {QStringLiteral("lobby"), plain(s(invited_, "name"))},
                          {QStringLiteral("koth"), invited_.value(QStringLiteral("koth")).toBool()},
                          {QStringLiteral("duel"), invited_.value(QStringLiteral("duel")).toBool()},  // a private match
                          {QStringLiteral("left"), int(std::max<qint64>(0, (invitedUntilMs_ - now() + 999) / 1000))}};
    return {{QStringLiteral("list"), QJsonObject{{QStringLiteral("at"), invitableAt_}, {QStringLiteral("players"), players}}},
            {QStringLiteral("got"), got}};
}

// The game's asks: invite_list (stop=1: its screen left), invite_send name=, invite_answer id= accept=1|0
bool MenuBridge::askInvite(const QString& verb, const QHash<QString, QString>& keys) {
    if (verb == QLatin1String("invite_list")) {
        if (keys.value(QStringLiteral("stop")) == QLatin1String("1")) {
            inviteListWanted_.invalidate();
            inviteListTimer_.stop();
            return true;
        }
        if (lobby_.isEmpty()) return refuse(verb, tr("You are not in a lobby.")), true;
        if (!server_->serverHas(QStringLiteral("invite"))) return refuse(verb, tr("This server has no invites.")), true;
        server_->send({{QStringLiteral("type"), QStringLiteral("lobby_invitable")}});
        inviteListWanted_.start();
        if (!inviteListTimer_.isActive()) inviteListTimer_.start();
        return true;
    }
    if (verb == QLatin1String("invite_send")) {
        const QString name = keys.value(QStringLiteral("name")).trimmed();
        if (lobby_.isEmpty()) return refuse(verb, tr("You are not in a lobby.")), true;
        if (name.isEmpty()) return refuse(verb, tr("Choose a player to invite.")), true;
        server_->send({{QStringLiteral("type"), QStringLiteral("lobby_invite")}, {QStringLiteral("name"), name}});
        return true;
    }
    if (verb == QLatin1String("invite_answer")) {
        const QString id = keys.value(QStringLiteral("id"));
        const bool accept = keys.value(QStringLiteral("accept")) == QLatin1String("1");
        if (invited_.isEmpty() || s(invited_, "invite") != id) return refuse(verb, tr("That invite is over.")), true;
        if (accept && !lobby_.isEmpty()) return refuse(verb, tr("You are in a lobby: leave it first.")), true;
        QJsonObject msg{{QStringLiteral("type"), QStringLiteral("lobby_invite_answer")},
                        {QStringLiteral("invite"), id},
                        {QStringLiteral("accept"), accept}};
        if (accept) {  // the join's own words, as askLobbyJoin sends them
            msg.insert(QStringLiteral("character"), QString());
            msg.insert(QStringLiteral("link"), server_->linkType());
            if (controller_->serverRttMs() >= 0) msg.insert(QStringLiteral("server_rtt"), controller_->serverRttMs());
        }
        applog::write(QStringLiteral("bridge: the lobby invite %1").arg(accept ? QStringLiteral("accepted") : QStringLiteral("declined")));
        invited_ = {};
        invitedUntilMs_ = 0;
        server_->send(msg);
        return true;
    }
    return false;
}

// The server's invite messages. An error answering an invite is the general one's (onServerMessage shows it).
bool MenuBridge::onInviteMessage(const QJsonObject& msg) {
    const QString type = s(msg, "type");
    if (type == QLatin1String("lobby_invitable")) {
        if (!lobby_.isEmpty() && s(msg, "lobby") == s(lobby_, "id")) {
            invitable_ = msg.value(QStringLiteral("players")).toArray();
            invitableAt_ = now();
        }
    } else if (type == QLatin1String("lobby_invite_sent")) {
        showMessage(tr("Invite sent to %1.").arg(s(msg, "name")));
        for (int i = 0; i < invitable_.size(); i++) {
            QJsonObject p = invitable_.at(i).toObject();
            if (s(p, "name") == s(msg, "name")) {
                p.insert(QStringLiteral("invited"), true);
                invitable_.replace(i, p);
            }
        }
        refreshInvitable();
    } else if (type == QLatin1String("lobby_invite_result")) {
        const QString name = s(msg, "name"), result = s(msg, "result");
        if (result == QLatin1String("accepted")) showMessage(tr("%1 accepted your invite.").arg(name));
        else if (result == QLatin1String("declined")) showMessage(tr("%1 declined your invite.").arg(name), true);
        else if (result == QLatin1String("expired")) showMessage(tr("%1 did not answer your invite.").arg(name), true);
        else if (result == QLatin1String("full")) showMessage(tr("%1 could not join: your lobby is full.").arg(name), true);
        else if (result == QLatin1String("busy")) showMessage(tr("%1 is busy now: your invite is withdrawn.").arg(name), true);
        refreshInvitable();  // its row is no longer "Invited" (or the player is gone from the list)
    } else if (type == QLatin1String("lobby_invited")) {
        invited_ = msg;
        invitedUntilMs_ = now() + qint64(msg.value(QStringLiteral("seconds")).toDouble(45) * 1000.0);
        applog::write(QStringLiteral("bridge: a lobby invite came"));
    } else if (type == QLatin1String("lobby_invite_gone")) {
        if (s(msg, "invite") != s(invited_, "invite")) return true;
        invited_ = {};
        invitedUntilMs_ = 0;
        const QString reason = s(msg, "reason");
        if (reason == QLatin1String("lobby_gone")) showMessage(tr("The invite is over: that lobby is gone."), true);
        else if (reason == QLatin1String("expired")) showMessage(tr("The invite ran out."));
    } else if (type == QLatin1String("lobby_invite_closed")) {
        // the answer DECLINE: nothing more to show
    } else {
        return false;
    }
    markDirty();
    return true;
}
