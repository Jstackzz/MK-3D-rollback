// The online menu's TOURNAMENT screens (docs/PROTOCOL.md 1.15 and 3.6), part of online.cpp (included there, inside its
// namespaces, so they draw with the lobby's own pieces: Rows, Panel, Cell, Chat). The owner's (2026-12-05): a
// tournament mode like Tekken 7's, for 8 or 16 players.
//
//  - Tour: QUICK TOURNAMENT, CREATE TOURNAMENT, JOIN BY CODE and, under them, the tournaments there are, in a grid;
//  - TourCreate: its size, format, rounds, private or not;
//  - TourRoom: the tournament the player is in. Its left panel is one page at a time of what the launcher lists
//    (ui.json's tournament.pages: the players, each round of the bracket, the results at the end; LEFT and RIGHT
//    turn the pages), under it what the player can do (READY, WATCH, START TOURNAMENT, LEAVE TOURNAMENT), on the
//    right the chat, where the tournament itself says who meets whom and who advanced.
//
// Everything shown is the launcher's word; nothing of the bracket is worked out here.

constexpr float kTourListTop = 196;
constexpr int kTourListRows = 6;

std::map<std::string, std::string> g_tour_create;  // the tournament being made: its options
int g_tour_page = 0;          // the room's page shown
Clock::time_point g_tour_asked;     // the list last asked for
Clock::time_point g_tour_leave_at;  // LEAVE TOURNAMENT chosen once: again within a moment leaves

uint32_t TourColour(const std::string& name) {
    return name == "gold" ? kGold : name == "lit" ? kLit : name == "plain" ? kPlain : name == "dim" ? kDim
           : name == "red" ? kRed : kSoft;
}

void Tour(uint32_t pressed, std::vector<Text>& out, const Json& ui) {
    const std::vector<Json>& list = ui["tournaments"]["list"].a;
    if (Since(g_tour_asked) > 20) {  // the launcher keeps the list current for a minute after each ask
        g_tour_asked = Clock::now();
        uilink::Ask("tournaments");
    }
    std::vector<Row> rows = {{"quick", "QUICK TOURNAMENT"}, {"create", "CREATE TOURNAMENT"}, {"code", "JOIN BY CODE"}};
    for (const Json& t : list) rows.push_back({"join", Upper(Plain(t["name"].Str(), 22)), "", t["open"].Bool()});
    int& cursor = g_cursor[Screen::Tour];
    Move(cursor, rows, pressed);
    Window(cursor, 3, kTourListRows, int(list.size()));
    if (pressed & menu::kBack) {
        Play(kSoundBack);
        return Go(Screen::Top);
    }
    if (pressed & menu::kConfirm) {
        const Row& at = rows[size_t(cursor)];
        Play(kSoundConfirm);
        g_left_at = {};
        if (at.id == "quick") {
            uilink::Ask("tour_quick");
        } else if (at.id == "create") {
            g_tour_create.clear();
            return Go(Screen::TourCreate);
        } else if (at.id == "code") {
            g_code = "AAAAA";
            g_code_at = 0;
            g_code_for.clear();
            Go(Screen::Code);
            g_code_tour = true;
            return;
        } else {
            const Json& t = list[size_t(cursor - 3)];
            if (t["locked"].Bool()) {
                g_code = "0000";
                g_code_at = 0;
                g_code_for = t["code"].Str();
                Go(Screen::Code);
                g_code_tour = true;
                return;
            }
            uilink::Ask("tour_join", {{"code", t["code"].Str()}});
        }
    }
    out.push_back({"TOURNAMENT", kLeft, kTitleY, 0, kGold, 2});
    const std::vector<Row> head(rows.begin(), rows.begin() + 3);
    Rows(out, head, cursor);
    const FontSize& f = g_ui.cells;
    const float x0 = EdgeLeft(), x1 = EdgeRight();
    struct Line {
        std::string name, format, players, status;
    };
    std::vector<Line> lines;
    float format_w = 0, players_w = 0, status_w = 0;
    for (const Json& t : list) {
        Line line{Plain(t["name"].Str(), 32), Plain(t["format"].Str(), 12),
                  std::to_string(t["players"].Int()) + "/" + std::to_string(t["size"].Int()), Plain(t["status"].Str(), 12)};
        format_w = std::max(format_w, Width(Letters(line.format, f), f));
        players_w = std::max(players_w, Width(line.players, f));
        status_w = std::max(status_w, Width(Letters(line.status, f), f));
        lines.push_back(std::move(line));
    }
    const float w = x1 - x0;
    const std::vector<Column> cols = Lay(x0, x1,
                                         {{"NAME"},
                                          {"FORMAT", 0, format_w, w * 0.22f},
                                          {"PLAYERS", 1, players_w, w * 0.2f},
                                          {"STATUS", 0, status_w, w * 0.2f}});
    const float top = Grid(out, cols, kTourListTop, kTourListRows);
    if (list.empty()) Cell(out, {"", x0, x1}, top, "No tournaments yet: create one", kDim);
    for (int i = g_scroll; i < int(lines.size()) && i < g_scroll + kTourListRows; i++) {
        const Line& l = lines[size_t(i)];
        const bool on = cursor == i + 3, open = rows[size_t(i + 3)].enabled;
        const float y = top + kRowH * float(i - g_scroll);
        if (on) Fill(x0 + 1, y, x1 - 1, y + kRowH - 1, kRowLit);
        Cell(out, cols[0], y, l.name, on ? kCursor : open ? kPlain : kDim);
        Cell(out, cols[1], y, l.format, on ? kCursor : open ? kSoft : kDim);
        Cell(out, cols[2], y, l.players, on ? kGold : open ? kSoft : kDim);
        Cell(out, cols[3], y, l.status, on ? kCursor : open ? kSoft : kDim);
    }
    Note(out, list.size() > size_t(kTourListRows)
                  ? std::to_string(cursor > 2 ? cursor - 2 : 1) + " OF " + std::to_string(list.size())
                  : "");
    Hint(out, "A  SELECT      B  BACK");
}

void TourCreate(uint32_t pressed, std::vector<Text>& out, const Json& ui) {
    std::vector<Row> rows = Options(ui["tournament_options"], &g_tour_create);
    rows.push_back({"create", "CREATE"});
    rows.push_back({"back", "BACK"});
    int& cursor = g_cursor[Screen::TourCreate];
    Move(cursor, rows, pressed);
    const Row& at = rows[size_t(cursor)];
    if ((pressed & menu::kBack) || ((pressed & menu::kConfirm) && at.id == "back")) {
        Play(kSoundBack);
        return Go(Screen::Tour);
    }
    if (at.id == "create") {
        if (pressed & menu::kConfirm) {
            std::vector<std::pair<std::string, std::string>> keys(g_tour_create.begin(), g_tour_create.end());
            uilink::Ask("tour_create", keys);
            Play(kSoundConfirm);
            g_left_at = {};
        }
    } else if (const std::string next = Turn(at, pressed); !next.empty()) {
        g_tour_create[at.id] = next;
        rows[size_t(cursor)].value = Upper(Plain(next, 24));
    }
    out.push_back({"CREATE TOURNAMENT", kLeft, kTitleY, 0, kGold, 2});
    Rows(out, rows, cursor, kRowsY, 0, 99, true);
    Hint(out, "LEFT RIGHT  CHANGE      A  SELECT      B  BACK");
}

// one page of the room's panel from x0 to x1: its title and which page it is along the head, its rows under it, each
// cell in the colour the launcher names; the last columns as wide as their texts, the first ones (`split` of them: a
// bracket's two players) sharing what is left
void TourPage(std::vector<Text>& out, const Json& page, int at, int pages, float x0, float x1) {
    const FontSize& f = g_ui.cells;
    const std::vector<Json>& cols = page["cols"].a;
    const std::vector<Json>& rows = page["rows"].a;
    const size_t n = std::max<size_t>(1, cols.size());
    const size_t split = n >= 3 ? 2 : 1;
    std::vector<Column> lay(n);
    float right = x1;
    for (size_t c = n; c-- > split;) {
        float widest = Width(Letters(Plain(cols[c]["head"].Str(), 16), f), f);
        for (const Json& r : rows)
            if (c < r["cells"].a.size()) widest = std::max(widest, Width(Letters(Plain(r["cells"].a[c].Str(), 32), f), f));
        const float width = std::min((x1 - x0) * 0.34f, std::ceil(widest) + 2 * kPad);
        lay[c] = {"", right - width, right, c < cols.size() ? int(cols[c]["align"].Int()) : 0};
        right -= width;
    }
    for (size_t c = 0; c < split; c++) {
        const float share = (right - x0) / float(split);
        lay[c] = {"", x0 + share * float(c), c + 1 == split ? right : x0 + share * float(c + 1), 0};
    }
    const float head = kGridTop + kHeadH, bottom = head + kRowH * float(kMemberRows);
    Panel(x0, kGridTop, x1, bottom);
    Fill(x0 + 1, kGridTop + 1, x1 - 1, head - 1, kHeadGround);
    for (int i = 1; i < kMemberRows; i++) Fill(x0 + 1, head + kRowH * float(i), x1 - 1, head + kRowH * float(i) + 1, kRule);
    for (size_t c = 1; c < n; c++) Fill(lay[c].left, head, lay[c].left + 1, bottom - 1, kRule);
    Fill(x0 + 1, head - 1, x1 - 1, head + 1, kEdgeLine);
    const float head_y = Middle(kGridTop, kHeadH, g_ui.menu);
    const std::string which = pages > 1 ? std::to_string(at + 1) + " OF " + std::to_string(pages) : "";
    const float room = x1 - x0 - 2 * kPad - (which.empty() ? 0 : Width(which, g_ui.menu) + 12);
    out.push_back({Fit(Upper(Plain(page["title"].Str(), 40)), room, g_ui.menu), x0 + kPad + 2, head_y, 0, kGold, 1});
    if (!which.empty()) out.push_back({which, x1 - kPad - 2, head_y, 2, kSoft, 1});
    for (size_t i = 0; i < rows.size() && i < size_t(kMemberRows); i++) {
        const Json& r = rows[i];
        const float y = head + 1 + kRowH * float(i);
        if (r["lit"].Bool()) Fill(x0 + 1, y, x1 - 1, y + kRowH - 1, kRowLit);
        for (size_t c = 0; c < n && c < r["cells"].a.size(); c++)
            Cell(out, lay[c], y, Plain(r["cells"].a[c].Str(), 32),
                 TourColour(c < r["colors"].a.size() ? r["colors"].a[c].Str() : ""));
    }
}

void TourRoom(uint32_t pressed, std::vector<Text>& out, const Json& ui) {
    const Json& t = ui["tournament"];
    if (g_typing) {
        Typing();
        pressed = 0;
    } else if ((pressed & menu::kSquare) || (ImGui::IsKeyPressed(ImGuiKey_T, false) && Since(g_screen_since) > 0.3)) {
        StartTyping();
        pressed = 0;
    }
    std::vector<Row> rows = Options(t["actions"]);
    if (rows.empty()) rows.push_back({"leave", "LEAVE TOURNAMENT"});
    int& cursor = g_cursor[Screen::TourRoom];
    // The cursor stays on its row (by its key) when the launcher's list changes under it, as the lobby room's does
    // (Room): kept by its place in the list it moved onto another row by itself, and the next A did that instead (the
    // host's SHUFFLE DRAW became LEAVE TOURNAMENT when the tournament was started from the launcher). A row that is
    // gone: READY (NOT READY) where there is one. And READY coming (the player's match called) takes the cursor: a
    // player who waited on LEAVE TOURNAMENT, the only row before the start, is on READY for it, as before.
    int ready_at = -1;
    for (size_t i = 0; i < rows.size() && ready_at < 0; i++)
        if (rows[i].id == "ready" || rows[i].id == "unready") ready_at = int(i);
    if (ready_at >= 0 && !g_tour_had_ready) {
        cursor = ready_at;
    } else if (!g_tour_row.empty() && (size_t(cursor) >= rows.size() || rows[size_t(cursor)].id != g_tour_row)) {
        int to = -1;
        for (size_t i = 0; i < rows.size() && to < 0; i++)
            if (rows[i].id == g_tour_row) to = int(i);
        for (size_t i = 0; i < rows.size() && to < 0; i++)
            if (rows[i].id == "ready" || rows[i].id == "unready") to = int(i);
        cursor = std::max(to, 0);
    }
    g_tour_had_ready = ready_at >= 0;
    Move(cursor, rows, pressed);
    g_tour_row = rows[size_t(cursor)].id;
    const Row& at = rows[size_t(cursor)];
    // the pages: the launcher's choice (the player's own match, the round being played, the results) whenever that
    // changes, LEFT and RIGHT from there
    const std::vector<Json>& pages = t["pages"].a;
    const int count = int(pages.size());
    if (const int said = int(t["page"].Int()); said != g_tour_page_said) {
        g_tour_page_said = said;
        g_tour_page = said;
    }
    const bool leaving = at.id == "leave" && Since(g_tour_leave_at) < 4.0;
    if (at.values.size() > 1 && (pressed & (menu::kLeft | menu::kRight))) {
        g_chosen[at.id] = {Turn(at, pressed), Clock::now() + std::chrono::seconds(30)};
    } else if (count > 1 && (pressed & (menu::kLeft | menu::kRight))) {
        g_tour_page = (g_tour_page + ((pressed & menu::kLeft) ? count - 1 : 1)) % count;
        Play(kSoundMove);
    }
    g_tour_page = std::clamp(g_tour_page, 0, std::max(0, count - 1));
    // B never leaves a tournament by itself (leaving one that runs forfeits): it goes to LEAVE TOURNAMENT, which asks
    // once more while the tournament is on
    if (pressed & menu::kBack) {
        for (size_t i = 0; i < rows.size(); i++)
            if (rows[i].id == "leave") cursor = int(i);
        Play(kSoundBack);
    } else if (pressed & menu::kConfirm) {
        const bool sure = at.id != "leave" || t["state"].Str() != "running" || leaving;
        Play(at.id == "leave" ? kSoundBack : kSoundConfirm);
        if (!sure) {
            g_tour_leave_at = Clock::now();
        } else {
            std::vector<std::pair<std::string, std::string>> keys = {{"what", at.id}};
            if (!at.values.empty()) {
                std::string value = at.value;
                for (const std::string& v : at.values)
                    if (Upper(Plain(v, 24)) == at.value) value = v;
                keys.push_back({"value", value});
            }
            uilink::Ask("tour_act", keys);
            if (at.id == "leave") {
                g_left_at = Clock::now();
                g_tour_leave_at = {};
                g_tour_asked = {};
                return Go(Screen::Tour);
            }
        }
    }
    const float x0 = EdgeLeft(), x1 = EdgeRight();
    const float split = std::round(x0 + (x1 - x0 - kGap) * kSplit);
    std::string code = "CODE " + Upper(Plain(t["code"].Str(), 8));
    if (!t["password"].Str().empty()) code += "   PASSWORD " + Plain(t["password"].Str(), 16);
    std::string title = Upper(Plain(t["name"].Str(), 24));
    if (title.empty()) title = "TOURNAMENT";
    const float room = x1 - x0 - Width(code, g_ui.menu) - 24;
    const bool big = Width(title, g_ui.title) <= room;
    const FontSize& lettering = big ? g_ui.title : g_ui.menu;
    out.push_back({code, x1, kRoomTitleY + lettering.middle - g_ui.menu.middle, 2, kSoft, 1});
    out.push_back({Fit(title, room, lettering), x0, kRoomTitleY, 0, kGold, big ? 2 : 1});
    if (leaving) Note(out, "A AGAIN TO LEAVE: YOUR MATCHES ARE FORFEITED", kRed);
    else Note(out, Upper(t["text"].Str()));
    if (count > 0) TourPage(out, pages[size_t(g_tour_page)], g_tour_page, count, x0, split);
    // a row's value (WATCH's match) beside its name in the cells' letters, within the left panel's width
    std::vector<Row> shown = rows;
    for (size_t i = 0; i < shown.size(); i++) {
        Row& r = shown[i];
        if (r.value.empty()) continue;
        std::string value = r.value;
        for (const std::string& v : r.values)
            if (Upper(Plain(v, 24)) == r.value) value = Plain(v, 24);
        const bool on = int(i) == cursor;
        if (on && r.values.size() > 1) value = "< " + value + " >";
        // (Deadly Alliance writes the rows bigger than its small print: its titles' size is the nearer measure)
        const float left = x0 + kPad + 2 + std::max(Width(r.label, g_ui.menu), Width(r.label, g_ui.title)) + 14;
        out.push_back({Fit(Letters(value, g_ui.cells), split - kPad - left, g_ui.cells), left,
                       kActionsY + kActionStep * float(i) + g_ui.menu.middle - g_ui.cells.middle, 0,
                       on ? kGold : kSoft, 3});
        r.value.clear();
    }
    Rows(out, shown, cursor, kActionsY, 0, 99, false, x0 + kPad + 2, kActionStep);
    // the tournament's size and format, at the foot of the left panel's column
    out.push_back({Fit(Upper(Plain(t["kind"].Str(), 60)), split - x0, g_ui.menu), x0, kChatBottom - g_ui.menu.line + 4, 0, kDim, 1});
    Chat(out, t["chat"], split + kGap, x1);
    Hint(out, g_typing ? "ENTER  SEND      ESC  CANCEL"
                       : rows[size_t(cursor)].values.size() > 1 ? "LEFT RIGHT  MATCH      A  SELECT      SQUARE  CHAT"
                       : count > 1 ? "LEFT RIGHT  PAGE      A  SELECT      SQUARE  CHAT"
                                   : "A  SELECT      SQUARE  CHAT");
}
