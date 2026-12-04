#pragma once
// The Support page, shown as SOCIALS since 2.0.7 (the owner: "change the support option in the launcher to
// socials"): where to follow ImTheBlindGuy (YouTube, Twitch); each opens in the browser.
#include "Widgets.h"

class SupportPage : public Page {
    Q_OBJECT
public:
    explicit SupportPage(QWidget* parent = nullptr);
};
