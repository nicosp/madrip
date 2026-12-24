/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The window's language: madrip's translations are in its resources
 * (:/i18n/madrip_LANG.qm, from translations/madrip_LANG.ts); Qt's own
 * come from where Qt keeps them, where it has them.  libmadrip's and
 * libmadrip-app's messages, gettext's, are put in the same language.
 */

#include "translations.h"

#include <QCoreApplication>
#include <QDir>
#include <QLibraryInfo>
#include <QTranslator>
#include <QtGlobal>

#include <clocale>
#include <string>

#include <madrip-app/madrip-app.h>

QString configuredLanguage(const QString &configPath, bool noConfig)
{
    QString language = QStringLiteral("auto");
    if (noConfig)
        return language;
    madrip_ctx *ctx = nullptr;
    madrip_settings *settings = nullptr;
    madrip_error err;
    QByteArray path = configPath.toUtf8();
    /* The window reads them again, and says what is wrong in them. */
    madrip_settings_options so;
    madrip_settings_options_init(&so);
    so.path = path.isEmpty() ? nullptr : path.constData();
    if ((ctx = madrip_ctx_new(&err)) &&
        (settings = madrip_settings_new(ctx, &so, &err))) {
        const char *v = madrip_settings_get(settings, "gui", "language",
                                            nullptr);
        if (v && *v)
            language = QString::fromUtf8(v).trimmed();
    }
    madrip_settings_free(settings);
    madrip_ctx_free(ctx);
    return language;
}

QStringList availableLanguages()
{
    QStringList codes{QStringLiteral("en")};
    const QStringList files =
        QDir(QStringLiteral(":/i18n"))
            .entryList({QStringLiteral("madrip_*.qm")}, QDir::Files,
                       QDir::Name);
    for (const QString &f : files)
        codes << f.mid(7, f.size() - 7 - 3); /* madrip_LANG.qm */
    return codes;
}

static QLocale installQtTranslations(const QString &language);

/* The libraries' messages, which gettext translates, in @locale's
 * language, as the window's are: LANGUAGE, which gettext reads before the
 * locale, and English for C, so that the two never differ.  Before the
 * libraries say anything, or gettext would keep what it had looked up. */
static void librariesSpeak(const QLocale &locale)
{
    qputenv("LANGUAGE", locale.language() == QLocale::C
                            ? QByteArrayLiteral("en")
                            : locale.name().toUtf8());
#ifdef LC_MESSAGES
    /* gettext does not read LANGUAGE where LC_MESSAGES is C, or C.UTF-8
     * (glibc's), so a C one is changed for a locale that is installed:
     * the language's own, else English, which says the same untranslated.
     * Setting it, even to what it was, also has gettext look its
     * catalogues up again. */
    const char *now = std::setlocale(LC_MESSAGES, nullptr);
    std::string was = now ? now : "C";
    if (was == "C" || was == "POSIX" || was.rfind("C.", 0) == 0) {
        const std::string own = locale.name().toStdString();
        const std::string names[] = {own + ".UTF-8", own + ".utf8",
                                     "en_US.UTF-8", "en_US.utf8"};
        for (const std::string &name : names)
            if (std::setlocale(LC_MESSAGES, name.c_str()))
                break;
    } else {
        std::setlocale(LC_MESSAGES, was.c_str());
    }
#endif
}

QLocale installTranslations(const QString &language)
{
    QLocale used = installQtTranslations(language);
    librariesSpeak(used);
    return used;
}

/* The texts of Qt's own buttons that the window has, for a language Qt has
 * none of (Greek): in madrip's catalogue, under Qt's context, where a
 * language Qt has is still read from Qt's first. */
[[maybe_unused]] static const char *const qtButtons[] = {
    QT_TRANSLATE_NOOP("QPlatformTheme", "OK"),
    QT_TRANSLATE_NOOP("QPlatformTheme", "Save"),
    QT_TRANSLATE_NOOP("QPlatformTheme", "Cancel"),
    QT_TRANSLATE_NOOP("QPlatformTheme", "Close"),
};

static QLocale installQtTranslations(const QString &language)
{
    static QTranslator madrip, qt;
    QLocale locale = language.isEmpty() ||
                             language.compare(QLatin1String("auto"),
                                              Qt::CaseInsensitive) == 0
                         ? QLocale::system()
                         : QLocale(language);
    QCoreApplication::removeTranslator(&madrip);
    QCoreApplication::removeTranslator(&qt);
    if (locale.language() == QLocale::English ||
        locale.language() == QLocale::C ||
        !madrip.load(locale, QStringLiteral("madrip"), QStringLiteral("_"),
                     QStringLiteral(":/i18n")))
        return QLocale::c();
    QCoreApplication::installTranslator(&madrip);
    if (qt.load(locale, QStringLiteral("qtbase"), QStringLiteral("_"),
                QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
        QCoreApplication::installTranslator(&qt);
    QLocale::setDefault(locale);
    return locale;
}
