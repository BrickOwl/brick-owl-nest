// Copyright (C) 2026 Brick Owl Ltd
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QtGui/QColor>

// The Brick Owl Nest colours, from brickowl.com and the owl brick logo: the site's header blue
// frames the app, owl orange marks what writes to Brick Owl and what changed, and the brick greys
// are everything else. All text colours have at least a 4.5:1 contrast on their backgrounds.

namespace Brand {

struct Colors
{
    QColor window;        // window background
    QColor surface;       // lists, tables, input fields
    QColor alternate;     // every other table row
    QColor toolbar;       // toolbars, table headers, buttons
    QColor border;
    QColor text;
    QColor mutedText;
    QColor panel;         // panel title bars, like the site's header
    QColor panelText;
    QColor selection;     // selected rows
    QColor selectionText;
    QColor accent;        // owl orange: badges and "changed" markers
    QColor changed;       // background of fields changed since the import
    QColor link;
    QColor ok;
    QColor warning;
    QColor error;
};

inline const Colors &colors(bool dark)
{
    static const Colors light {
        QColor(0xF4F5F5), QColor(0xFFFFFF), QColor(0xF6F7F7), QColor(0xE9EBEB), QColor(0xD3D7DA),
        QColor(0x23272A), QColor(0x5C6166), QColor(0x25C8FF), QColor(0x0B2A36),
        QColor(0xD4F4FF), QColor(0x23272A), QColor(0xF7931E), QColor(0xFFF1DC), QColor(0x0064CD),
        QColor(0x2E7D32), QColor(0xB85C00), QColor(0xC43C35),
    };
    static const Colors darkColors {
        QColor(0x1B1E21), QColor(0x24282C), QColor(0x292E32), QColor(0x2E3338), QColor(0x3A4046),
        QColor(0xE8EAEB), QColor(0xA4ABB1), QColor(0x1C93BC), QColor(0x0B1F27),
        QColor(0x1F4E5F), QColor(0xE8EAEB), QColor(0xFBB03B), QColor(0x4A3A1E), QColor(0x5DB8F0),
        QColor(0x7CC47F), QColor(0xFBB03B), QColor(0xF08A84),
    };
    return dark ? darkColors : light;
}

// whether a palette is a dark one, judged by its window colour
inline bool isDark(const QColor &windowColor)
{
    return windowColor.lightnessF() < 0.5;
}

// The site's Bootstrap buttons: plain, primary (dialog default buttons) and the orange
// "warning" style for the actions that write to Brick Owl (property brickOwlWrite=true)
inline const char *buttonStyleSheet()
{
    return R"(
QPushButton {
    padding: 4px 12px; min-height: 20px; border-radius: 4px;
    color: #333333; background-color: #F5F5F5;
    background-image: none;
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #FFFFFF, stop:1 #E6E6E6);
    border: 1px solid #CCCCCC; border-bottom-color: #B3B3B3;
}
QPushButton:hover, QPushButton:pressed, QPushButton:checked { background: #E6E6E6; }
QPushButton:disabled { color: #8A8F94; background: #F0F0F0; border-color: #DDDDDD; }
QPushButton:default {
    color: #FFFFFF; border-color: #0044CC #0044CC #002A80;
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #0088CC, stop:1 #0044CC);
}
QPushButton:default:hover, QPushButton:default:pressed { background: #0044CC; }
QPushButton:default:disabled { color: #EAF4FB; background: #8CC4E6; border-color: #7FA6E6; }
QPushButton[brickOwlWrite="true"], QToolButton[brickOwlWrite="true"] {
    color: #FFFFFF; border: 1px solid #F89406; border-bottom-color: #AD6704; border-radius: 4px;
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #FBB450, stop:1 #F89406);
}
QPushButton[brickOwlWrite="true"] { padding: 4px 10px; }
QToolButton[brickOwlWrite="true"] { padding: 1px; margin: 3px 1px; }
QPushButton[brickOwlWrite="true"]:hover, QToolButton[brickOwlWrite="true"]:hover,
QPushButton[brickOwlWrite="true"]:pressed, QToolButton[brickOwlWrite="true"]:pressed { background: #F89406; }
QToolButton[brickOwlWrite="true"]:disabled { color: #FFFFFF; background: #FBD49A; border-color: #F3C98C; }
)";
}

} // namespace Brand
