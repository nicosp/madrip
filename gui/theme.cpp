/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "theme.h"

#include <QApplication>
#include <QPainter>
#include <QPalette>
#include <QProxyStyle>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleHints>
#include <QStyleOption>

#ifdef MADRIP_GUI_PORTAL
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusVariant>
#endif

#ifdef MADRIP_GUI_PORTAL
/* The portal's SettingChanged signal, for Auto (at file scope: moc does
 * not take classes in an anonymous namespace). */
class MadripPortalListener : public QObject {
    Q_OBJECT

  public slots:
    void settingChanged(const QString &space, const QString &key,
                        const QDBusVariant &value);
};
#endif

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

#ifdef MADRIP_GUI_PORTAL
/*
 * The XDG desktop portal's colour scheme, which GNOME and KDE give: 1
 * prefers dark, 2 light, 0 says nothing; -1 when there is no portal.
 * Qt's GTK platform theme takes its first guess from the GTK theme's name
 * and hears of the scheme only when it changes, so it can start light on
 * a dark desktop: the portal is asked at the start, and listened to.
 */
int portalScheme = -1;

QVariant unwrap(QVariant v)
{
    while (v.metaType() == QMetaType::fromType<QDBusVariant>())
        v = v.value<QDBusVariant>().variant();
    return v;
}

int readPortalScheme()
{
    for (const char *method : {"ReadOne", "Read"}) { /* Read: older */
        QDBusMessage m = QDBusMessage::createMethodCall(
            QStringLiteral("org.freedesktop.portal.Desktop"),
            QStringLiteral("/org/freedesktop/portal/desktop"),
            QStringLiteral("org.freedesktop.portal.Settings"),
            QString::fromLatin1(method));
        m << QStringLiteral("org.freedesktop.appearance")
          << QStringLiteral("color-scheme");
        QDBusMessage reply =
            QDBusConnection::sessionBus().call(m, QDBus::Block, 1000);
        if (reply.type() == QDBusMessage::ReplyMessage &&
            !reply.arguments().isEmpty())
            return static_cast<int>(unwrap(reply.arguments().first()).toUInt());
    }
    return -1;
}

#endif

bool systemIsDark()
{
#ifdef MADRIP_GUI_PORTAL
    if (portalScheme == 1 || portalScheme == 2)
        return portalScheme == 1;
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    return QGuiApplication::styleHints()->colorScheme() ==
           Qt::ColorScheme::Dark;
#else
    return false;
#endif
}

/* What the application looks like now: the platform's own look, or
 * Fusion with a light or a dark palette. */
enum class Look { Unset,
                  Native,
                  FusionLight,
                  FusionDark };
Look applied = Look::Unset;
bool nativeDarkFails = false; /* the platform's look stayed light */

/* Fusion, its boxes to tick outlined in the dark: it draws the outline
 * darker than the window, which a dark one all but hides. */
class FusionStyle : public QProxyStyle {
  public:
    FusionStyle() : QProxyStyle(QStringLiteral("Fusion"))
    {
    }

    void drawPrimitive(PrimitiveElement element, const QStyleOption *option,
                       QPainter *painter,
                       const QWidget *widget) const override
    {
        QProxyStyle::drawPrimitive(element, option, painter, widget);
        if ((element != PE_IndicatorCheckBox &&
             element != PE_IndicatorItemViewItemCheck) ||
            option->palette.color(QPalette::Window).lightness() >= 128)
            return;
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, false);
        painter->setBrush(Qt::NoBrush);
        painter->setPen(option->palette.color(QPalette::PlaceholderText));
        painter->drawRect(option->rect.adjusted(0, 0, -1, -1));
        painter->restore();
    }
};

void setStyleNamed(const QString &name)
{
    if (name.compare(QLatin1String("fusion"), Qt::CaseInsensitive) == 0) {
        if (!dynamic_cast<FusionStyle *>(QApplication::style()))
            QApplication::setStyle(new FusionStyle);
        return;
    }
    /* Setting a style re-polishes every widget, even the same style. */
    if (QApplication::style()->name().compare(name, Qt::CaseInsensitive) != 0)
        QApplication::setStyle(name);
}

void setLook(Look look)
{
    if (look == applied)
        return;
    applied = look;
    if (look == Look::Native) {
        setStyleNamed(nativeStyle);
        QApplication::setPalette(QPalette()); /* the platform's palette */
    } else {
        setStyleNamed(QStringLiteral("Fusion"));
        QApplication::setPalette(look == Look::FusionDark
                                     ? darkPalette()
                                     : QApplication::style()->standardPalette());
    }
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
    Look fusion = dark ? Look::FusionDark : Look::FusionLight;

    /* The platform's own look when it says its scheme is the one wanted,
     * and its colours turn out so; else (many Linux desktops, which stay
     * light, and Qt before 6.8, which cannot ask) Fusion and madrip's
     * palette.  A platform found not to do dark is not asked again. */
    bool platformDark = false;
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    platformDark = QGuiApplication::styleHints()->colorScheme() ==
                   Qt::ColorScheme::Dark;
#endif
    if (platformDark != dark || (dark && nativeDarkFails)) {
        setLook(fusion);
        return;
    }
    setLook(Look::Native);
    if (themeIsDark() != dark) {
        nativeDarkFails = nativeDarkFails || dark;
        setLook(fusion);
    }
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

#ifdef MADRIP_GUI_PORTAL
void MadripPortalListener::settingChanged(const QString &space, const QString &key,
                                          const QDBusVariant &value)
{
    if (space == QLatin1String("org.freedesktop.appearance") &&
        key == QLatin1String("color-scheme")) {
        portalScheme = static_cast<int>(unwrap(value.variant()).toUInt());
        if (current == Theme::Auto)
            apply();
    }
}
#endif

void applyTheme(Theme theme)
{
#ifdef MADRIP_GUI_PORTAL
    static MadripPortalListener *listener = nullptr;
    if (!listener) {
        listener = new MadripPortalListener;
        listener->setParent(qApp);
        portalScheme = readPortalScheme();
        QDBusConnection::sessionBus().connect(
            QStringLiteral("org.freedesktop.portal.Desktop"),
            QStringLiteral("/org/freedesktop/portal/desktop"),
            QStringLiteral("org.freedesktop.portal.Settings"),
            QStringLiteral("SettingChanged"), listener,
            SLOT(settingChanged(QString, QString, QDBusVariant)));
    }
#endif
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

#ifdef MADRIP_GUI_PORTAL
#include "theme.moc"
#endif
