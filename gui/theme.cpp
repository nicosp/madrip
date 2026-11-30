/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "theme.h"

#include <QApplication>
#include <QPalette>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleHints>

namespace {

QString nativeStyle;      /* the platform's style, before any change */
Theme current = Theme::Auto;
QMetaObject::Connection following; /* the system's scheme, for Auto */

QPalette darkPalette()
{
    const QColor window(0x2b, 0x2d, 0x31), base(0x1f, 0x21, 0x24),
        text(0xe6, 0xe8, 0xeb), dim(0x8b, 0x91, 0x99),
        highlight(0x5b, 0x6c, 0xf0), button(0x35, 0x38, 0x3d);
    QPalette p;
    p.setColor(QPalette::Window, window);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, base);
    p.setColor(QPalette::AlternateBase, window);
    p.setColor(QPalette::ToolTipBase, base);
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::PlaceholderText, dim);
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, button);
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::BrightText, Qt::white);
    p.setColor(QPalette::Highlight, highlight);
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::Link, QColor(0x7d, 0xa7, 0xff));
    p.setColor(QPalette::Light, button.lighter(130));
    p.setColor(QPalette::Midlight, button.lighter(115));
    p.setColor(QPalette::Mid, button.darker(130));
    p.setColor(QPalette::Dark, base.darker(130));
    p.setColor(QPalette::Shadow, Qt::black);
    for (auto role : {QPalette::WindowText, QPalette::Text,
                      QPalette::ButtonText})
        p.setColor(QPalette::Disabled, role, dim);
    p.setColor(QPalette::Disabled, QPalette::Highlight, button);
    return p;
}

bool systemIsDark()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    return QGuiApplication::styleHints()->colorScheme() ==
           Qt::ColorScheme::Dark;
#else
    return false;
#endif
}

/* The platform's own look, as it was before anything was changed. */
void useNative()
{
    QApplication::setStyle(nativeStyle);
    QApplication::setPalette(QPalette()); /* the platform's palette */
}

void useFusion(bool dark)
{
    QApplication::setStyle(QStringLiteral("Fusion"));
    QApplication::setPalette(dark ? darkPalette()
                                  : QApplication::style()->standardPalette());
}

void apply()
{
    if (nativeStyle.isEmpty())
        nativeStyle = QApplication::style()->name();
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    if (current == Theme::Auto)
        QGuiApplication::styleHints()->unsetColorScheme();
    else
        QGuiApplication::styleHints()->setColorScheme(
            current == Theme::Dark ? Qt::ColorScheme::Dark
                                   : Qt::ColorScheme::Light);
#endif
    bool dark = current == Theme::Dark ||
                (current == Theme::Auto && systemIsDark());
    /* The platform's own look, if its colours are the ones wanted; many
     * Linux desktops' are light whatever is asked, and older Qt cannot
     * ask: Fusion and madrip's palette then. */
    useNative();
    if (themeIsDark() != dark)
        useFusion(dark);
}

} // namespace

Theme themeFromName(const QString &name)
{
    if (name.compare(QLatin1String("dark"), Qt::CaseInsensitive) == 0)
        return Theme::Dark;
    if (name.compare(QLatin1String("light"), Qt::CaseInsensitive) == 0)
        return Theme::Light;
    return Theme::Auto;
}

void applyTheme(Theme theme)
{
    current = theme;
    QObject::disconnect(following);
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    if (theme == Theme::Auto)
        following = QObject::connect(QGuiApplication::styleHints(),
                                     &QStyleHints::colorSchemeChanged,
                                     qApp, [] { apply(); });
#endif
    apply();
}

bool themeIsDark()
{
    return QApplication::palette().color(QPalette::Window).lightness() < 128;
}
