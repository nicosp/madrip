/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "icons.h"

#include <QGuiApplication>
#include <QIconEngine>
#include <QImageReader>
#include <QPainter>
#include <QPalette>
#include <QPixmap>

namespace {

/* gui/icons/NAME.svg, compiled in as :/glyphs/NAME.svg. */
const char *const files[] = {"refresh", "open", "stop", "eject",
                             "play", "playback-stop", "menu", "rip"};

QString path(Glyph glyph)
{
    return QStringLiteral(":/glyphs/%1.svg")
        .arg(QLatin1String(files[static_cast<int>(glyph)]));
}

/* madrip's icon for a glyph, its SVG's black recoloured to the palette's
 * text colour for the mode (greyed when disabled) each time it is drawn:
 * it follows a light or dark scheme as it changes. */
class TintEngine : public QIconEngine {
  public:
    explicit TintEngine(Glyph glyph) : glyph_(glyph), svg_(path(glyph))
    {
    }

    void paint(QPainter *p, const QRect &rect, QIcon::Mode mode,
               QIcon::State state) override
    {
        qreal scale = p->device() ? p->device()->devicePixelRatioF() : 1.0;
        p->drawPixmap(rect, scaledPixmap(rect.size(), mode, state, scale));
    }

    QPixmap pixmap(const QSize &size, QIcon::Mode mode,
                   QIcon::State state) override
    {
        return scaledPixmap(size, mode, state, 1.0);
    }

    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State,
                         qreal scale) override
    {
        QPalette pal = QGuiApplication::palette();
        QColor colour = pal.color(mode == QIcon::Disabled ? QPalette::Disabled
                                                          : QPalette::Active,
                                  QPalette::WindowText);
        if (mode == QIcon::Selected)
            colour = pal.color(QPalette::HighlightedText);
        QPixmap pm = svg_.pixmap(size, scale);
        if (pm.isNull())
            return pm;
        QPainter p(&pm);
        p.setCompositionMode(QPainter::CompositionMode_SourceIn);
        p.fillRect(QRect(QPoint(0, 0), pm.size()), colour);
        return pm;
    }

    QIconEngine *clone() const override
    {
        return new TintEngine(glyph_);
    }
    QString key() const override
    {
        return QStringLiteral("madrip-glyph");
    }

  private:
    Glyph glyph_;
    QIcon svg_;
};

} // namespace

bool drawnIconsAvailable()
{
    return QImageReader::supportedImageFormats().contains("svg");
}

QIcon drawnIcon(Glyph glyph)
{
    if (!drawnIconsAvailable())
        return QIcon();
    return QIcon(new TintEngine(glyph));
}

QIcon glyphIcon(Glyph glyph)
{
    QIcon icon;
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    QIcon::ThemeIcon theme = QIcon::ThemeIcon::ViewRefresh;
    bool known = true;
    switch (glyph) {
    case Glyph::Refresh:
        theme = QIcon::ThemeIcon::ViewRefresh;
        break;
    case Glyph::Open:
        theme = QIcon::ThemeIcon::DocumentOpen;
        break;
    case Glyph::Stop:
        theme = QIcon::ThemeIcon::ProcessStop;
        break;
    case Glyph::Eject:
        theme = QIcon::ThemeIcon::MediaEject;
        break;
    case Glyph::Play:
        theme = QIcon::ThemeIcon::MediaPlaybackStart;
        break;
    case Glyph::PlaybackStop:
        theme = QIcon::ThemeIcon::MediaPlaybackStop;
        break;
    case Glyph::Menu:
    case Glyph::Rip:
        known = false;
        break;
    }
    if (known)
        icon = QIcon::fromTheme(theme);
#else
    static const char *const names[] = {
        "view-refresh", "document-open", "process-stop",
        "media-eject", "media-playback-start", "media-playback-stop",
        "application-menu", "tools-rip-audio-cd"};
    icon = QIcon::fromTheme(QLatin1String(names[static_cast<int>(glyph)]));
#endif
    /* Names Qt's list has not: the freedesktop spec's, and Breeze's for
     * ripping (as K3b's). */
    if (icon.isNull() && glyph == Glyph::Menu)
        icon = QIcon::fromTheme(QStringLiteral("application-menu"));
    if (icon.isNull() && glyph == Glyph::Rip)
        icon = QIcon::fromTheme(QStringLiteral("tools-rip-audio-cd"));
    return icon.isNull() ? drawnIcon(glyph) : icon;
}
