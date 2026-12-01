#include "SupportPage.h"

#include <QDesktopServices>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

#include "Rows.h"

SupportPage::SupportPage(QWidget* parent) : Page(parent) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(40, 0, 40, 0);
    root->addStretch(1);
    auto* across = new QHBoxLayout;
    across->addStretch(1);
    auto* rows = new RowPanel(nullptr, 1100);
    across->addWidget(rows);
    across->addStretch(1);
    root->addLayout(across);
    root->addStretch(1);

    // the channels as their owner gave them (the YouTube handle is spelled with a small L and a capital i)
    const struct {
        QString title, text, shown;
        QUrl url;
    } channels[] = {
        {tr("YouTube"), tr("Videos. Opens in your browser."), QStringLiteral("youtube.com/@lmTheBIindGuy"),
         QUrl(QStringLiteral("https://www.youtube.com/@lmTheBIindGuy/videos"))},
        {tr("Twitch"), tr("Live streams. Opens in your browser."), QStringLiteral("twitch.tv/imtheblindguy"),
         QUrl(QStringLiteral("https://www.twitch.tv/imtheblindguy"))},
    };
    for (const auto& c : channels) {
        const QUrl url = c.url;
        const QString shown = c.shown;
        Row* r = rows->action(c.title, [url] { QDesktopServices::openUrl(url); }, c.text);
        r->value = [shown] { return shown; };
    }
    rows->setHelp(tr("Support: follow ImTheBlindGuy on YouTube and Twitch."));
}
