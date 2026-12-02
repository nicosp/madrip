/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The window's language: madrip's translations are in its resources
 * (:/i18n/madrip_LANG.qm, from translations/madrip_LANG.ts); Qt's own
 * come from where Qt keeps them, where it has them.
 */

#include "translations.h"

#include <QCoreApplication>
#include <QDir>
#include <QLibraryInfo>
#include <QTranslator>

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
    if (madrip_ctx_new(&ctx, &err) == MADRIP_OK &&
        madrip_settings_new(&settings, &err) == MADRIP_OK &&
        madrip_settings_load(settings, path.isEmpty() ? nullptr : path.constData(),
                             ctx, nullptr, nullptr, &err) == MADRIP_OK) {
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

QLocale installTranslations(const QString &language)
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
