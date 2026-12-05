#include "Style.h"

#include <QRegularExpression>

#include "Theme.h"

#include <QFontDatabase>
#include <QGuiApplication>
#include <QHash>
#include <QImage>
#include <QPainter>

namespace style {

QPalette palette() {
    QPalette p;
    const QColor bg(0x0c, 0x0c, 0x0e), base(0x10, 0x10, 0x13), text(0xe9, 0xe4, 0xdc), mid(0x24, 0x24, 0x2a);
    p.setColor(QPalette::Window, bg);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, base);
    p.setColor(QPalette::AlternateBase, QColor(0x15, 0x15, 0x19));
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, QColor(0x1e, 0x1e, 0x23));
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::Highlight, QColor(0x8e, 0x0e, 0x1c));
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::ToolTipBase, QColor(0x1a, 0x1a, 0x1f));
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::PlaceholderText, QColor(0x6f, 0x69, 0x64));
    p.setColor(QPalette::Mid, mid);
    p.setColor(QPalette::Disabled, QPalette::Text, QColor(0x6a, 0x66, 0x62));
    p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(0x6a, 0x66, 0x62));
    p.setColor(QPalette::Disabled, QPalette::WindowText, QColor(0x6a, 0x66, 0x62));
    return p;
}

QString sheet() {
    return QStringLiteral(R"QSS(
* { font-family: "Segoe UI"; font-size: 10pt; color: #E9E4DC; }
QMainWindow, QWidget#Root, QStackedWidget, QScrollArea, QScrollArea > QWidget > QWidget { background: #0C0C0E; }
QDialog { background: #121215; }
QToolTip { background: #1A1A1F; color: #E9E4DC; border: 1px solid #8E0E1C; padding: 4px; }

/* header */
QWidget#Header {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #2B0509, stop:0.42 #140A0B, stop:1 #0C0C0E);
    border-bottom: 2px solid #8E0E1C;
}
QLabel#TitleMain { font-family: "Bahnschrift"; font-size: 34pt; font-weight: 800; color: #E31D2B; background: transparent; }
QLabel#TitleSub  { font-family: "Bahnschrift"; font-size: 34pt; font-weight: 300; color: #F4EEE6; background: transparent; }
QLabel#Tagline   { color: #A1958B; font-size: 9pt; background: transparent; }
QLabel#Emblem    { background: transparent; }

QPushButton#GameButton {
    font-family: "Bahnschrift"; font-size: 10pt; font-weight: 600;
    background: #141417; color: #B5ACA3; border: 1px solid #34343C; border-radius: 0px; padding: 8px 14px;
}
QPushButton#GameButton:hover { color: #FFFFFF; border-color: #B3121F; }
QPushButton#GameButton:checked {
    color: #FFFFFF; border: 1px solid #E0303D;
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #A1101C, stop:1 #5C0710);
}
QPushButton#AccountButton {
    background: #18181C; border: 1px solid #45454D; border-radius: 15px; padding: 6px 16px; font-weight: 600;
}
QPushButton#AccountButton:hover { border-color: #E0303D; }

/* navigation */
QWidget#NavBar { background: #111114; border-bottom: 1px solid #26262C; }
QPushButton#NavButton {
    font-family: "Bahnschrift"; font-size: 11pt; font-weight: 600;
    background: transparent; color: #A8A19A; border: none; border-bottom: 3px solid transparent;
    padding: 11px 10px 8px 10px;
}
QPushButton#NavButton:hover { color: #FFFFFF; }
QPushButton#NavButton:checked { color: #FFFFFF; border-bottom: 3px solid #D0142A; }

/* page furniture */
QLabel#PageTitle { font-family: "Bahnschrift"; font-size: 22pt; font-weight: 700; color: #F4EEE6; }
QLabel#PageSubtitle { color: #9A928A; font-size: 10pt; }
QFrame#Card { background: #141418; border: 1px solid #24242A; border-radius: 6px; }
QLabel#CardTitle { font-family: "Bahnschrift"; font-size: 11pt; font-weight: 700; color: #E31D2B; background: transparent; }
QLabel#Muted { color: #8E8780; background: transparent; }
QLabel#Big { font-family: "Bahnschrift"; font-size: 16pt; font-weight: 700; color: #FFFFFF; background: transparent; }
QLabel#StatValue { font-family: "Bahnschrift"; font-size: 18pt; font-weight: 700; color: #FFFFFF; background: transparent; }
QLabel#StatLabel { color: #8E8780; font-size: 8pt; background: transparent; }
QLabel#Warning { color: #F0B35A; background: transparent; }
QLabel#Rank { font-family: "Bahnschrift"; font-size: 11pt; font-weight: 700; color: #E8B04B; background: transparent; }
QFrame#Card QLabel, QFrame#Card QCheckBox { background: transparent; }
QFrame#Card QStackedWidget, QFrame#Card QStackedWidget > QWidget { background: transparent; }

/* controls */
QPushButton {
    background: #1E1E23; border: 1px solid #34343C; border-radius: 4px; padding: 7px 14px;
}
QPushButton:hover { border-color: #B3121F; background: #24242A; }
QPushButton:pressed { background: #2C0A0E; }
QPushButton:disabled { color: #5E5A57; border-color: #26262B; background: #16161A; }
QPushButton#Primary {
    font-family: "Bahnschrift"; font-size: 15pt; font-weight: 700; color: #FFFFFF;
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #C4141F, stop:1 #6E0912);
    border: 1px solid #F0404C; border-radius: 4px; padding: 12px 30px;
}
QPushButton#Primary:hover { background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #DA1B27, stop:1 #820B15); }
QPushButton#Primary:disabled { color: #8E6A6C; background: #2A1416; border-color: #3E2023; }
QPushButton#Primary[searching="true"] {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #34343C, stop:1 #1C1C21); border-color: #6A6A74;
}
QPushButton#Primary[compact="true"] { font-size: 11pt; padding: 6px 14px; }  /* beside plain buttons in a row */
QComboBox, QLineEdit, QSpinBox, QPlainTextEdit, QTextBrowser {
    background: #0F0F12; border: 1px solid #34343C; border-radius: 4px; padding: 5px 8px;
    selection-background-color: #8E0E1C; selection-color: #FFFFFF;
}
QComboBox:hover, QLineEdit:focus, QSpinBox:focus { border-color: #B3121F; }
QComboBox::drop-down { border: none; width: 22px; }
QSpinBox::up-button, QSpinBox::down-button { width: 22px; border: none; background: #1A1A1F; }
QSpinBox::up-button:hover, QSpinBox::down-button:hover { background: #5A0911; }
QComboBox QAbstractItemView { background: #141418; border: 1px solid #8E0E1C; selection-background-color: #5A0911; }
QCheckBox { spacing: 8px; }
QCheckBox::indicator { width: 16px; height: 16px; border: 1px solid #4A4A52; background: #0F0F12; border-radius: 3px; }
QCheckBox::indicator:checked { background: #B3121F; border-color: #F0404C; }
QProgressBar { background: #0F0F12; border: 1px solid #34343C; border-radius: 4px; text-align: center; min-height: 18px; }
QProgressBar::chunk { background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #6E0912, stop:1 #D0142A); border-radius: 3px; }

QListWidget#CharacterGrid { background: transparent; border: none; outline: none; }
QListWidget#CharacterGrid::item {
    background: #1A1A1F; border: 1px solid #2C2C33; border-radius: 4px; color: #DCD5CC; padding: 4px;
}
QListWidget#CharacterGrid::item:hover { border-color: #8E0E1C; color: #FFFFFF; }
QListWidget#CharacterGrid::item:selected {
    color: #FFFFFF; border: 1px solid #F03445;
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #7A0C16, stop:1 #3A060B);
}
QListWidget { background: #101013; border: 1px solid #24242A; border-radius: 4px; }
QTableWidget { background: #101013; alternate-background-color: #141418; gridline-color: #1F1F25;
               border: 1px solid #24242A; border-radius: 4px; selection-background-color: #5A0911; }
QHeaderView::section { background: #18181C; color: #C9C1B8; border: none; border-bottom: 2px solid #8E0E1C;
                       padding: 6px 8px; font-weight: 600; }
QTableCornerButton::section { background: #18181C; border: none; }
QTabWidget::pane { border: 1px solid #24242A; border-radius: 4px; top: -1px; }
QTabBar::tab { background: #141418; border: 1px solid #24242A; padding: 7px 16px; color: #A8A19A; }
QTabBar::tab:selected { color: #FFFFFF; border-bottom: 2px solid #D0142A; }
QGroupBox { border: 1px solid #24242A; border-radius: 6px; margin-top: 18px; padding: 12px 10px 10px 10px; background: #141418; }
QGroupBox::title { subcontrol-origin: margin; left: 10px; padding: 0 4px; color: #E31D2B;
                   font-family: "Bahnschrift"; font-weight: 700; }
QScrollBar:vertical { background: #0E0E10; width: 10px; margin: 0; }
QScrollBar::handle:vertical { background: #2E2E35; border-radius: 4px; min-height: 30px; }
QScrollBar::handle:vertical:hover { background: #8E0E1C; }
QScrollBar::add-line, QScrollBar::sub-line { height: 0; width: 0; }
QScrollBar:horizontal { background: #0E0E10; height: 10px; }
QScrollBar::handle:horizontal { background: #2E2E35; border-radius: 4px; min-width: 30px; }

/* footer */
QWidget#Footer { background: #09090B; border-top: 1px solid #26262C; }
QWidget#Footer QLabel { color: #8E8780; font-size: 9pt; background: transparent; }
QLabel#Dot { font-size: 12pt; }

/* match found */
QLabel#MatchFound { font-family: "Bahnschrift"; font-size: 28pt; font-weight: 800; color: #E31D2B; }

/* the focus a controller (or Tab) moves: gold, over hover and checked */
QPushButton:focus, QComboBox:focus, QListWidget:focus, QTableWidget:focus, QSpinBox:focus, QLineEdit:focus {
    border-color: #F2C14E;
}
QPushButton#Primary:focus { border: 1px solid #FFE7A3; color: #FFF4D6; }
QPushButton#GameButton:focus { color: #F2C14E; border-color: #F2C14E; }
QPushButton#NavButton:focus { color: #F2C14E; }
QCheckBox:focus { color: #F2C14E; }
QListWidget#CharacterGrid:focus::item:selected { border: 1px solid #F2C14E; }
)QSS");
}

// The new layout's sheet, for what is not painted by the launcher itself (Rows.h, Shell.h): the tables, lists and
// logs, a popup's own buttons and boxes, the Jukebox's and the set-up screen's controls. @F@ is the typeface, @n@ a
// size in the 1920-wide design's pixels (theme::px).
QString layoutSheet() {
    QString s = QStringLiteral(R"(
QWidget { color: #f1e8da; font-family: "@F@"; font-size: @19@px; }
QMainWindow { background: #070605; }
QDialog { background: #15110f; }
QToolTip { background: #15110f; color: #f1e8da; border: 1px solid #8b5e1a; padding: 6px; }
QLabel { background: transparent; }
QLabel#Big { font-size: @28@px; font-weight: 700; color: #f1e8da; }
QLabel#Muted, QLabel#PageSubtitle, QLabel#HelpLine, QLabel#StatLabel { color: #a59a8b; }
QLabel#Warning { color: #ff5a4f; font-weight: 600; }
QLabel#Rank { color: #eebd55; font-weight: 700; }
QLabel#StatValue { font-size: @34@px; font-weight: 800; }
QLabel#PanelTitle, QLabel#CardTitle { color: #a59a8b; font-size: @18@px; font-weight: 700; letter-spacing: 3px; }
QLabel#PageTitle { color: #eebd55; font-size: @30@px; font-weight: 800; letter-spacing: 3px; }
QPushButton { background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #1a1412, stop:1 #100c0b);
    border: 1px solid #3d2f27; border-radius: 6px; padding: @10@px @22@px; color: #f1e8da; font-weight: 700;
    letter-spacing: 1.5px; min-height: @26@px; }
QPushButton:hover { border-color: #8b5e1a; }
QPushButton:focus, QPushButton:checked { background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #b3161c, stop:1 #5a090c);
    border: 2px solid #eebd55; color: #ffffff; outline: none; }
QPushButton:disabled { color: #6e655a; border-color: #2a211c; }
QPushButton#Primary { border-color: #8b5e1a; }
QPushButton:flat { background: transparent; border: none; color: #eebd55; }
QLineEdit, QComboBox, QSpinBox { background: #0b0908; border: 1px solid #3d2f27; border-radius: 6px;
    padding: @7@px @10@px; selection-background-color: #5c0a0c; min-height: @24@px; }
QLineEdit:focus, QComboBox:focus, QSpinBox:focus { border: 2px solid #eebd55; }
QComboBox::drop-down { border: none; width: @30@px; }
QComboBox QAbstractItemView { background: #15110f; border: 1px solid #8b5e1a; selection-background-color: #2a1714;
    selection-color: #ffe9a8; outline: none; }
QCheckBox { spacing: @10@px; }
QCheckBox::indicator { width: @20@px; height: @20@px; border: 2px solid #3d2f27; border-radius: 4px; background: #0b0908; }
QCheckBox::indicator:checked { background: #d0181f; border-color: #eebd55; }
QCheckBox:focus { color: #ffffff; }
QCheckBox::indicator:focus { border-color: #eebd55; }
QTableView, QListView, QTreeView { background: transparent; border: none; alternate-background-color: transparent;
    gridline-color: transparent; outline: none; font-weight: 600; selection-background-color: #2a1714;
    selection-color: #ffe9a8; }
QTableView::item, QListView::item { padding: @4@px @8@px; border: 0px; border-bottom: 1px solid rgba(61, 47, 39, 110); }
QTableView::item:selected, QListView::item:selected { background: #2a1714; color: #ffe9a8;
    border-top: 2px solid #eebd55; border-bottom: 2px solid #eebd55; }
QHeaderView { background: transparent; }
QHeaderView::section { background: transparent; color: #a59a8b; border: none; border-bottom: 1px solid #3d2f27;
    padding: @6@px @8@px; font-weight: 700; letter-spacing: 2px; font-size: @16@px; }
QTableCornerButton::section { background: transparent; border: none; }
QListWidget#ChoiceList { font-size: @23@px; font-weight: 700; }
QListWidget#ChoiceList::item { border: 2px solid transparent; border-radius: 6px; color: #f1e8da; }
QListWidget#ChoiceList::item:selected { border: 2px solid #eebd55; background: #2a1714; color: #ffffff; }
QPlainTextEdit, QTextEdit, QTextBrowser { background: rgba(11, 9, 8, 150); border: 1px solid #3d2f27;
    border-radius: 6px; color: #a59a8b; selection-background-color: #5c0a0c; }
QAbstractScrollArea#RowScroll, QWidget#RowContent { background: transparent; }
QScrollArea { background: transparent; border: none; }
QScrollArea > QWidget > QWidget { background: transparent; }
QScrollBar:vertical { background: transparent; width: @12@px; margin: 2px; }
QScrollBar::handle:vertical { background: #3d2f27; border-radius: 4px; min-height: 30px; }
QScrollBar::handle:vertical:hover { background: #8b5e1a; }
QScrollBar:horizontal { background: transparent; height: @12@px; margin: 2px; }
QScrollBar::handle:horizontal { background: #3d2f27; border-radius: 4px; min-width: 30px; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0px; height: 0px; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QProgressBar { background: #2b2420; border: none; border-radius: 5px; max-height: 10px; min-height: 10px; color: transparent; }
QProgressBar::chunk { background: #d0181f; border-radius: 5px; }
QGroupBox { border: 1px solid #3d2f27; border-radius: 8px; margin-top: 20px; padding-top: 14px; font-weight: 700;
    color: #a59a8b; letter-spacing: 2px; }
QGroupBox::title { subcontrol-origin: margin; left: 14px; padding: 0 6px; }
QFrame#Card { background: rgba(17, 13, 12, 170); border: 1px solid #3d2f27; border-radius: 10px; }
QMenu { background: #15110f; border: 1px solid #8b5e1a; padding: 4px; }
QMenu::item { padding: 6px 22px; }
QMenu::item:selected { background: #2a1714; color: #ffe9a8; }
QMessageBox QLabel { font-size: @21@px; }
QSlider::groove:horizontal { height: 8px; background: #2b2420; border-radius: 4px; }
QSlider::handle:horizontal { width: 16px; margin: -5px 0; border-radius: 8px; background: #eebd55; }
QSlider::sub-page:horizontal { background: #d0181f; border-radius: 4px; }
)");
    s.replace(QStringLiteral("@F@"), theme::family());
    static const QRegularExpression size(QStringLiteral("@(\\d+)@"));
    for (QRegularExpressionMatch m = size.match(s); m.hasMatch(); m = size.match(s))
        s.replace(m.capturedStart(), m.capturedLength(), QString::number(theme::px(m.captured(1).toInt())));
    return s;
}

QPixmap linkIcon(const QString& link, int size) {
    const bool wifi = link == QLatin1String("wifi");
    if (!wifi && link != QLatin1String("ethernet")) return {};
    const qreal dpr = qGuiApp ? qGuiApp->devicePixelRatio() : 1.0;
    QPixmap pm(QSize(size, size) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const qreal s = size;
    if (wifi) {
        const QColor c(0xF0, 0xB3, 0x5A);
        const QPointF o(s / 2, s * 0.84);  // the fan's point
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawEllipse(o, s * 0.085, s * 0.085);
        p.setPen(QPen(c, s * 0.1, Qt::SolidLine, Qt::RoundCap));
        p.setBrush(Qt::NoBrush);
        for (qreal r : {s * 0.3, s * 0.52, s * 0.74})
            p.drawArc(QRectF(o.x() - r, o.y() - r, 2 * r, 2 * r), 45 * 16, 90 * 16);
    } else {
        const QColor c(0x7C, 0xC6, 0x7A);
        const qreal w = s * 0.16, gap = s * 0.08, left = (s - 4 * w - 3 * gap) / 2, bottom = s * 0.92;
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        for (int i = 0; i < 4; i++) {
            const qreal h = s * (0.3 + 0.2 * i);
            p.drawRoundedRect(QRectF(left + i * (w + gap), bottom - h, w, h), w * 0.25, w * 0.25);
        }
    }
    return pm;
}

QString linkName(const QString& link) {
    if (link == QLatin1String("wifi")) return QObject::tr("Wi-Fi");
    if (link == QLatin1String("ethernet")) return QObject::tr("Wired (Ethernet)");
    if (link == QLatin1String("other")) return QObject::tr("Other connection");
    return QObject::tr("Connection type unknown");
}

QPixmap logo(int height) {
    // drawn at the screen's scale (150 % makes a 76 px logo 114 pixels), from the 320 px tall resource
    const qreal dpr = qGuiApp ? qGuiApp->devicePixelRatio() : 1.0;
    const QImage img(QStringLiteral(":/logo/mk3d-logo.png"));
    QPixmap pm = QPixmap::fromImage(img.scaledToHeight(qRound(height * dpr), Qt::SmoothTransformation));
    pm.setDevicePixelRatio(dpr);
    return pm;
}

QIcon appIcon() {
    QIcon icon;
    for (int size : {16, 24, 32, 48, 64, 128, 256})
        icon.addFile(QStringLiteral(":/logo/icon-%1.png").arg(size), QSize(size, size));
    return icon;
}

QString rankKey(const QString& title) {
    QString key;
    for (const QChar c : title.trimmed().toLower()) {
        if ((c >= QLatin1Char('a') && c <= QLatin1Char('z')) || (c >= QLatin1Char('0') && c <= QLatin1Char('9')))
            key += c;
        else if ((c == QLatin1Char(' ') || c == QLatin1Char('-')) && !key.isEmpty() && !key.endsWith(QLatin1Char('-')))
            key += QLatin1Char('-');
    }
    while (key.endsWith(QLatin1Char('-'))) key.chop(1);
    return key;
}

qreal rankScale(const QString& title, const QString& gameId) {
    // Eldest God and the MK ranks above it (MK King, MK Emperor, MK God, and MK God Prime in Deadly Alliance only),
    // whose -big pictures are 1.5 x 0.85 times as wide as its and 0.85 as tall, the badge in the middle of the box:
    // drawn 15% smaller at the same scale; their regular ones, the other games' pages', have as much area as Eldest
    // God's in their own shape (3 to 1): large only in Deadly Alliance
    static const QStringList larger = {QStringLiteral("eldest-god"), QStringLiteral("mk-king"),
                                       QStringLiteral("mk-emperor"), QStringLiteral("mk-god"),
                                       QStringLiteral("mk-god-prime")};
    return gameId == QLatin1String("mkda") && larger.contains(rankKey(title)) ? 1.3 : 1.0;
}

qreal rankLonger(const QString& title, const QString& gameId) {
    if (gameId != QLatin1String("mkda")) return 1.0;
    static const QHash<QString, qreal> longer = {
        {QStringLiteral("warrior"), 1.2},     {QStringLiteral("gladiator"), 1.2}, {QStringLiteral("master"), 1.2},
        {QStringLiteral("commander"), 1.2},   {QStringLiteral("grandmaster"), 1.4}, {QStringLiteral("warlord"), 1.4},
        {QStringLiteral("chosen-one"), 1.4},  {QStringLiteral("demi-god"), 1.4},  {QStringLiteral("god"), 1.45},
        {QStringLiteral("elder-god"), 1.45},  {QStringLiteral("titan"), 1.45}};
    return longer.value(rankKey(title), 1.0);
}

QPixmap trimmed(const QPixmap& pm) {
    if (pm.isNull()) return pm;
    const QImage img = pm.toImage().convertToFormat(QImage::Format_ARGB32);
    int left = img.width(), right = -1, top = img.height(), bottom = -1;
    for (int y = 0; y < img.height(); ++y) {
        const QRgb* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < img.width(); ++x) {
            if (qAlpha(row[x]) <= 8) continue;
            left = qMin(left, x);
            right = qMax(right, x);
            top = qMin(top, y);
            bottom = qMax(bottom, y);
        }
    }
    if (right < left || bottom < top) return pm;
    QPixmap out = pm.copy(left, top, right - left + 1, bottom - top + 1);
    out.setDevicePixelRatio(pm.devicePixelRatio());
    return out;
}

QPixmap rankBadge(const QString& title, int height, bool big, qreal wider) {
    const QString key = rankKey(title);
    if (key.isEmpty() || height <= 0) return {};
    // drawn at the screen's scale, scaled once per title and size (lists ask for every row)
    const qreal dpr = qGuiApp ? qGuiApp->devicePixelRatio() : 1.0;
    static QHash<QString, QPixmap> made;
    const QString id = QStringLiteral("%1/%2/%3/%4/%5").arg(key).arg(height).arg(dpr).arg(big ? 1 : 0).arg(wider);
    if (auto it = made.constFind(id); it != made.constEnd()) return *it;
    // a larger one's own picture (Eldest God's and the MK ranks' in Deadly Alliance), else the regular one
    QImage img = big ? QImage(QStringLiteral(":/ranks/%1-big.png").arg(key)) : QImage();
    if (img.isNull()) img = QImage(QStringLiteral(":/ranks/%1.png").arg(key));
    QPixmap pm;
    if (!img.isNull()) {
        img = img.scaledToHeight(qRound(height * dpr), Qt::SmoothTransformation);
        if (wider > 1) {  // the badge (without its box's see-through sides) stretched sideways, in its box or wider
            const QImage argb = img.convertToFormat(QImage::Format_ARGB32);
            int left = argb.width(), right = -1;
            for (int y = 0; y < argb.height(); ++y) {
                const QRgb* row = reinterpret_cast<const QRgb*>(argb.constScanLine(y));
                for (int x = 0; x < argb.width(); ++x)
                    if (qAlpha(row[x]) > 8) left = qMin(left, x), right = qMax(right, x);
            }
            if (right >= left) {
                const QImage badge = argb.copy(left, 0, right - left + 1, argb.height())
                                         .scaled(qRound((right - left + 1) * wider), argb.height(), Qt::IgnoreAspectRatio,
                                                 Qt::SmoothTransformation);
                QImage box(qMax(argb.width(), badge.width()), argb.height(), QImage::Format_ARGB32_Premultiplied);
                box.fill(Qt::transparent);
                QPainter(&box).drawImage((box.width() - badge.width()) / 2, 0, badge);
                img = box;
            }
        }
        pm = QPixmap::fromImage(img);
        pm.setDevicePixelRatio(dpr);
    }
    made.insert(id, pm);
    return pm;
}

}  // namespace style
