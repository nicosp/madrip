/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * madrip-gui: madrip in a window, over the same library and settings as
 * the command line.
 */

#include <QApplication>
#include <QCommandLineParser>

#include "mainwindow.h"
#include "translations.h"
#include <madrip/core.h>

int main(int argc, char **argv)
{
    /* Before the application: Qt registers the app ID with the desktop
     * portal as it starts if it has it, else only once the event loop
     * runs, by when the theme's colour scheme read has tied the D-Bus
     * connection to no app ID, and the portal refuses ("Connection
     * already associated with an application ID"). */
    QGuiApplication::setDesktopFileName(MainWindow::desktopFileName());
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("madrip"));
    QApplication::setApplicationVersion(QString::fromUtf8(madrip_version()));
    MainWindow::setUpApplication();

    QCommandLineParser args;
    args.setApplicationDescription(
        QApplication::translate("main", "Read audio CDs exactly."));
    args.addHelpOption();
    args.addVersionOption();
    QCommandLineOption config(
        QStringLiteral("config"),
        QApplication::translate("main", "The configuration file to read, in "
                                        "place of the one found."),
        QStringLiteral("FILE"));
    QCommandLineOption noConfig(
        QStringLiteral("no-config"),
        QApplication::translate("main", "Read no configuration file."));
    args.addOption(config);
    args.addOption(noConfig);
    args.process(app);

    /* The language the settings ask for, before the window says anything
     * (--help's text, printed before they are read, stays English). */
    installTranslations(configuredLanguage(args.value(config),
                                           args.isSet(noConfig)));
    MainWindow window(args.value(config), args.isSet(noConfig));
    window.show();
    return QApplication::exec();
}
