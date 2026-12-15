// Lobby invites (2.0.18, the owner's: "an invite button ... only visible to the host where you could invite people
// in that game that are only in game ... it pops up like the player name the rank has invited you and you have accept
// and decline"). Part of online.cpp (its unnamed namespace): the host's INVITE screen, and the invite a player got.
//
// The launcher's ui.json `invite`: `list` the players the host can invite ({name, rank, invited}, `at` 0 until the
// server answered), kept current while the screen is up (ask invite_list); `got` the invite this player has open
// ({id, from, rank, koth, left}) or null.

// INVITE in the lobby room (the launcher's action `invite`, the host's alone): the screen, its list asked for
Clock::time_point g_invite_asked;  // the list last asked for: again every 30 s while the screen is up

void OpenInvite() {
    uilink::Ask("invite_list");
    g_invite_asked = Clock::now();
    g_cursor[Screen::Invite] = 0;
    g_scroll = 0;
    Go(Screen::Invite);
}

constexpr int kInviteRows = 9;

// The players the host can invite, in a grid as LOBBIES has its lobbies: their name and rank, and the ones invited
// already. A invites the one under the cursor, B goes back to the room.
void Invite(uint32_t pressed, std::vector<Text>& out, const Json& ui) {
    bool host = false;  // INVITE is the host's: back to the room once it is not theirs (the host left, gave it)
    for (const Json& a : ui["lobby"]["actions"].a) host = host || a["key"].Str() == "invite";
    if (!host && Since(g_screen_since) > 2.5) return Go(Screen::Room);
    // the launcher keeps the list current for a minute after each ask: asked again while the screen stays up
    if (Since(g_invite_asked) > 30.0) {
        uilink::Ask("invite_list");
        g_invite_asked = Clock::now();
    }
    const Json& list = ui["invite"]["list"];
    const std::vector<Json>& players = list["players"].a;
    int& cursor = g_cursor[Screen::Invite];
    std::vector<Row> rows;
    for (const Json& p : players) rows.push_back({"send", Upper(Plain(p["name"].Str(), 20))});
    if (!rows.empty()) Move(cursor, rows, pressed);
    cursor = std::clamp(cursor, 0, std::max(0, int(rows.size()) - 1));
    Window(cursor, 0, kInviteRows, int(rows.size()));
    if (pressed & menu::kBack) {
        Play(kSoundBack);
        uilink::Ask("invite_list", {{"stop", "1"}});
        return Go(Screen::Room);
    }
    if ((pressed & menu::kConfirm) && !rows.empty()) {
        const Json& p = players[size_t(cursor)];
        if (p["invited"].Bool()) {
            Play(kSoundRefuse);
        } else {
            Play(kSoundConfirm);
            uilink::Ask("invite_send", {{"name", p["name"].Str()}});
        }
    }
    out.push_back({"INVITE", kLeft, kTitleY, 0, kGold, 2});
    const FontSize& f = g_ui.cells;
    const float x0 = EdgeLeft(), x1 = EdgeRight(), w = x1 - x0;
    // (the INVITE column wider than its head measures: Deception's lettering of it ran over the grid's edge)
    float rank_w = 0, state_w = Width("INVITED", g_ui.menu) + 12;
    for (const Json& p : players) {
        rank_w = std::max(rank_w, Width(Letters(Plain(p["rank"].Str(), 24), f), f));
        if (p["invited"].Bool()) state_w = std::max(state_w, Width("Invited", f));
    }
    const std::vector<Column> cols =
        Lay(x0, x1, {{"PLAYER"}, {"RANK", 0, rank_w, w * 0.34f}, {"INVITE", 0, state_w, w * 0.2f}});
    const float top = Grid(out, cols, kRowsY, kInviteRows);
    const bool asked = list["at"].Int() > 0;
    if (players.empty())
        Cell(out, {"", x0, x1}, top, asked ? "Nobody can be invited now" : "Looking for players", kDim);
    for (int i = g_scroll; i < int(players.size()) && i < g_scroll + kInviteRows; i++) {
        const Json& p = players[size_t(i)];
        const bool on = cursor == i;
        const float y = top + kRowH * float(i - g_scroll);
        if (on) Fill(x0 + 1, y, x1 - 1, y + kRowH - 1, kRowLit);
        Cell(out, cols[0], y, Plain(p["name"].Str(), 20), on ? kCursor : kPlain);
        Cell(out, cols[1], y, Plain(p["rank"].Str(), 24), on ? kCursor : kGold);
        if (p["invited"].Bool()) Cell(out, cols[2], y, "Invited", on ? kCursor : kSoft);
    }
    // who is listed, while nobody is
    Note(out, players.empty() && asked ? "PLAYERS IN THIS GAME, NOT SEARCHING, IN NO LOBBY OR MATCH" : "", kSoft);
    Hint(out, players.empty() ? "B  BACK" : "A  INVITE      B  BACK");
}

// ---- the invite this player got ----

std::atomic<bool> g_invite_up{false};  // its pop-up has the controllers (Pad): ACCEPT and DECLINE
// A fight running under it is paused by the game's own pause (START, Pad) while it is up, so nobody is hit meanwhile
// (the CPU, a second player, practice's dummy): resumed after a DECLINE or when the invite is over, as it was
std::atomic<bool> g_invite_pause{false};   // wanted paused (Pad presses START until it is)
std::atomic<bool> g_invite_resume{false};  // to be resumed (Pad: B, then START, until it runs)
bool g_invite_paused_it = false;
Clock::time_point g_invite_resume_since;

void InviteResume() {
    g_invite_pause = false;
    if (!g_invite_paused_it) return;
    g_invite_paused_it = false;
    g_invite_resume = true;
    g_invite_resume_since = Clock::now();
    LOGR("online: the fight resumes after the lobby invite");
}
std::string g_invite_answered;         // the invite answered here: gone from the screen before the launcher says so
Clock::time_point g_invite_joined;     // ACCEPT away from the main menu: when

// ACCEPT away from the main menu: until the game is back there (its online menu opens then, link.h WantOnlineMenu), a
// line says where the lobby is; the lobby left meanwhile (or never joined: refused), nothing is waited for
void ToTheLobby() {
    if (!link::OnlineMenuWanted() || g_open.load()) return;
    const Json& lobby = (*uilink::Now().ui)["lobby"];
    if (lobby.kind != Json::kObject) {
        if (Since(g_invite_joined) > 8.0) link::WantOnlineMenu(false);
        return;
    }
    if (!link::PlayerFree() && !link::LeavingForLobby()) return;
    const std::string host = Upper(Plain(lobby["host"].Str(), 20));
    menu::Rect(60, 436, 580, 468, 0xD0060507);
    const std::string room = host + (lobby["duel"].Bool() ? "'S MATCH" : "'S LOBBY");
    menu::Text(link::LeavingForLobby() ? "TO " + room : "YOU ARE IN " + room + "   GO TO THE MAIN MENU FOR IT",
               320, 444, 1, 14, kGold);
}

// Over whatever the game shows (its menus, the online menu, practice, a fight paused): the pop-up, NAME, their rank,
// HAS INVITED YOU TO THEIR LOBBY, ACCEPT and DECLINE, the time left; it has the controllers until answered. Over a
// fight that runs (arcade, versus, practice) the controls stay the player's: a line under the fight says who invited
// them and that pausing answers it. True while the pop-up has the screen (nothing else of the online menu this frame).
// the pop-up in the online menu: its words and box, for Ui to show in place of the screen's (empty: none)
std::vector<Text> g_invite_words;
std::vector<Box> g_invite_boxes;

bool Invited() {
    g_invite_words.clear();
    g_invite_boxes.clear();
    g_invite_over = false;
    if (g_invite_resume.load() && (!record::GamePaused() || Since(g_invite_resume_since) > 4.0)) g_invite_resume = false;
    ToTheLobby();
    const Json& got = (*uilink::Now().ui)["invite"]["got"];
    const std::string id = got.kind == Json::kObject ? got["id"].Str() : std::string();
    static std::string shown;
    static int cursor = 0;
    // a match has the game (it was taken for one, or one is found): the invite is over at the server as well
    // (practice kept after a search is a match to the menu, g_match, and no match to the player: shown there)
    if (id.empty() || id == g_invite_answered || !link::PlayerFree() || g_capture.load() ||
        (g_match.load() && !link::InSearchPractice())) {
        if (id.empty()) shown.clear();
        if (g_invite_up.load() && !link::LeavingForLobby()) InviteResume();  // over (ran out, withdrawn): as it was
        g_invite_up = false;
        return false;
    }
    const std::string from = Upper(Plain(got["from"].Str(), 20)), rank = Upper(Plain(got["rank"].Str(), 24));
    const int left = int(std::max<int64_t>(0, got["left"].Int()));
    const bool fight = framedata::FightOnScreen() || link::InSearchPractice();
    if (id != shown) {
        // as a match found (Announce): Scorpion's GET OVER HERE! with the launcher's Match found sound On, and no
        // control counts for ACCEPT or DECLINE until it is over and all were let go (the owner, 2026-12-09: "make
        // sure it still has the get over here from scorpion")
        shown = id;
        cursor = 0;
        menu::Rearm(kFoundQuiet);
        const bool sound = Setting(*uilink::Now().ui, "match_sound") != "OFF";
        Play(sound ? kSoundFound : kSoundConfirm);
        LOGR("online: a lobby invite came%s%s", sound ? " (GET OVER HERE!)" : "",
             fight ? ", over a fight: its controls are the invite's until it is answered" : "");
    }
    // over everything the player can be in, a fight too (practice, arcade, versus: the owner's "if their just in
    // practice mode then they could stil be invited"): the controllers are the pop-up's until it is answered
    g_invite_up = true;
    if (framedata::FightOnScreen() && !record::GamePaused() && !g_invite_paused_it) {
        g_invite_paused_it = true;
        g_invite_pause = true;
        LOGR("online: the fight is paused for the lobby invite");
    }
    const uint32_t pressed = menu::Pressed();
    if (pressed & (menu::kUp | menu::kDown)) cursor ^= 1, Play(kSoundMove);
    int answer = -1;  // 1 ACCEPT, 0 DECLINE
    if (pressed & menu::kConfirm) answer = cursor == 0;
    if (pressed & menu::kBack) answer = 0;
    if (answer >= 0) {
        uilink::Ask("invite_answer", {{"id", id}, {"accept", answer ? "1" : "0"}});
        g_invite_answered = id;
        g_invite_up = false;
        Play(answer ? kSoundConfirm : kSoundBack);
        menu::Rearm(0.3);
        LOGR("online: the lobby invite %s", answer ? "accepted" : "declined");
        // its lobby's matches are taken in the online menu: it opens at the game's main menu (at once when there); a
        // fight is left for it (ACCEPT leaves practice and joins), elsewhere the player goes back there
        // (practice kept after a search has the online menu open behind it: left all the same)
        if (answer && (fight || record::GamePaused())) {
            link::LeaveForLobby();
            g_invite_joined = Clock::now();
        } else if (answer && !g_open.load()) {
            link::WantOnlineMenu(true);
            g_invite_joined = Clock::now();
        }
        if (answer && (fight || record::GamePaused())) g_invite_pause = false, g_invite_paused_it = false;  // left
        else InviteResume();  // DECLINE: the fight goes on as it was
        return true;
    }
    // its words and box: in the online menu as the menu's own (the game's lettering, in place of the screen: Ui),
    // elsewhere over the game as LAUNCHER OPTIONS is
    std::vector<Text> words;
    const bool duel = got["duel"].Bool();  // to a private match
    words.push_back({duel ? "MATCH INVITE" : "LOBBY INVITE", 320, 136, 1, kGold, 2});
    float y = 180;
    words.push_back({from, 320, y, 1, kLit, 0});
    y += 25;
    if (!rank.empty()) {
        words.push_back({rank, 320, y, 1, kGold, 1});
        y += 20;
    }
    words.push_back({duel ? "HAS INVITED YOU TO A PRIVATE MATCH" : "HAS INVITED YOU TO THEIR LOBBY", 320, y, 1, kSoft, 1});
    y += 20;
    if (got["koth"].Bool()) words.push_back({"KING OF THE HILL", 320, y, 1, kSoft, 1});
    words.push_back({"ACCEPT", 320, 272, 1, cursor == 0 ? kCursor : kPlain, 0});
    words.push_back({"DECLINE", 320, 298, 1, cursor == 1 ? kCursor : kPlain, 0});
    words.push_back({"A  SELECT      B  DECLINE      " + std::to_string(left), 320, 330, 1, kDimLit, 1});
    const Box boxes[] = {{92, 124, 548, 356, 0xEC070709}, {92, 124, 548, 125, kEdgeLine}, {92, 355, 548, 356, kEdgeLine},
                         {92, 124, 93, 356, kEdgeLine}, {547, 124, 548, 356, kEdgeLine}};
    // The game draws it where it can, in its own lettering: in place of the online menu's screen, elsewhere (the main
    // menu, a screen without a fight) the same way with the veil (Ui, FrameStart). Over a fight (practice too) the fight
    // is paused under it and the game's pause menu would be drawn over the game's lettering: there it is drawn over all
    // of it, as LAUNCHER OPTIONS is
    if (GameDraws() && !(fight || record::GamePaused())) {
        g_invite_words = std::move(words);
        g_invite_boxes.assign(std::begin(boxes), std::end(boxes));
        g_invite_over = !(Visible() && !g_practice.load());
        return false;
    }
    menu::Veil(0.55f);
    for (const Box& b : boxes) menu::Rect(b.x0, b.y0, b.x1, b.y1, b.argb);
    for (const Text& t : words)
        menu::Text(t.s, t.x, t.y, t.align, t.style == 2 ? 26.0f : t.style == 0 ? 19.0f : 14.0f, t.argb);
    return true;
}
