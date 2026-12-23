/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "checkdialog.h"

#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QListWidget>
#include <QProgressBar>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

CheckDialog::CheckDialog(const QString &title, const QString &cue,
                         QWidget *parent)
    : QDialog(parent), progress_(new QProgressBar), lines_(new QListWidget),
      verdict_(new QLabel), button_(new QPushButton(tr("Stop")))
{
    setObjectName(QStringLiteral("checkDialog"));
    setWindowTitle(title);
    auto *layout = new QVBoxLayout(this);
    const QFileInfo file(cue);
    auto *what = new QLabel(
        QStringLiteral("<b>%1</b><br>%2")
            .arg(file.completeBaseName().toHtmlEscaped(),
                 QDir::toNativeSeparators(file.absolutePath())
                     .toHtmlEscaped()));
    what->setObjectName(QStringLiteral("checkCue"));
    what->setTextFormat(Qt::RichText);
    what->setWordWrap(true);
    layout->addWidget(what);
    progress_->setRange(0, 1000);
    progress_->setValue(0);
    progress_->setTextVisible(false);
    layout->addWidget(progress_);
    lines_->setObjectName(QStringLiteral("checkLines"));
    lines_->setSelectionMode(QAbstractItemView::NoSelection);
    lines_->setFocusPolicy(Qt::NoFocus);
    lines_->setWordWrap(true);
    layout->addWidget(lines_, 1);
    verdict_->setObjectName(QStringLiteral("verdict"));
    verdict_->setTextFormat(Qt::RichText);
    verdict_->setWordWrap(true);
    verdict_->setTextInteractionFlags(Qt::TextBrowserInteraction);
    verdict_->setText(tr("Reading its files…"));
    connect(verdict_, &QLabel::linkActivated, this, [](const QString &link) {
        QDesktopServices::openUrl(QUrl(link));
    });
    layout->addWidget(verdict_);
    auto *buttons = new QDialogButtonBox;
    button_->setObjectName(QStringLiteral("checkButton"));
    buttons->addButton(button_, QDialogButtonBox::RejectRole);
    connect(buttons, &QDialogButtonBox::rejected, this, &CheckDialog::reject);
    layout->addWidget(buttons);
    resize(560, 460);
}

void CheckDialog::setProgress(int thousandths)
{
    progress_->setValue(thousandths);
}

void CheckDialog::addLine(const QString &text, bool bad)
{
    auto *item = new QListWidgetItem(text);
    if (bad)
        item->setForeground(Qt::red);
    lines_->addItem(item);
}

void CheckDialog::finish(const QString &verdict, bool ok,
                         const QString &folder)
{
    running_ = false;
    if (ok)
        progress_->setValue(progress_->maximum());
    QString shown =
        QStringLiteral("<b>%1</b>").arg(verdict.toHtmlEscaped());
    if (!folder.isEmpty())
        shown += QStringLiteral(" <a href=\"%1\">%2</a>")
                     .arg(QUrl::fromLocalFile(folder).toString().toHtmlEscaped(),
                          tr("Open the folder").toHtmlEscaped());
    QPalette pal = palette();
    if (!ok)
        pal.setColor(QPalette::WindowText, Qt::red);
    verdict_->setPalette(pal);
    verdict_->setText(shown);
    button_->setText(tr("Close"));
    button_->setEnabled(true);
}

void CheckDialog::reject()
{
    if (!running_) {
        QDialog::reject();
        return;
    }
    button_->setEnabled(false);
    verdict_->setText(tr("Stopping…"));
    emit stopped();
}
