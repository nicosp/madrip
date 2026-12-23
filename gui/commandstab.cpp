/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "commandstab.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QScrollArea>
#include <QRegularExpression>
#include <QSet>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>

#include <madrip/encode.h>

namespace {

QString str(const char *s)
{
    return s ? QString::fromUtf8(s) : QString();
}

/* Every key of [@section]. */
QStringList keysOf(const madrip_config *config, const QByteArray &section)
{
    QStringList keys;
    const char *key, *value;
    for (size_t i = 0; madrip_config_entry_at(config, section.constData(), i,
                                              &key, &value, nullptr);
         i++)
        if (!keys.contains(str(key), Qt::CaseInsensitive))
            keys << str(key);
    return keys;
}

/* [@section] @key set to @value, or removed if @value is null; only if
 * that changes it. */
madrip_status put(madrip_config *config, const QString &section,
                  const QString &key, const QString &value,
                  madrip_error *err)
{
    QByteArray s = section.toUtf8(), k = key.toUtf8(), v = value.toUtf8();
    const char *now = madrip_config_get(config, s.constData(), k.constData());
    if (value.isNull() ? !now : (now && v == now))
        return MADRIP_OK;
    return madrip_config_set(config, s.constData(), k.constData(),
                             value.isNull() ? nullptr : v.constData(), err);
}

/* [@section] removed, its header with it. */
madrip_status clear(madrip_config *config, const QString &section,
                    madrip_error *err)
{
    QByteArray s = section.toUtf8();
    return madrip_config_remove_section(config, s.constData(), err);
}

/* The Tags choices: what madrip writes into a command's file. */
struct TagKind {
    const char *value, *label;
};
const TagKind tagKinds[] = {
    {"", QT_TRANSLATE_NOOP("CommandsTab", "Auto (by the extension)")},
    {"none", QT_TRANSLATE_NOOP("CommandsTab", "None: the command's own")},
    {"flac", QT_TRANSLATE_NOOP("CommandsTab", "FLAC")},
    {"mp4", QT_TRANSLATE_NOOP("CommandsTab", "MP4 (iTunes): .m4a")},
    {"id3v2", QT_TRANSLATE_NOOP("CommandsTab", "ID3v2: .mp3")},
    {"ogg", QT_TRANSLATE_NOOP("CommandsTab", "Ogg: Opus or Vorbis")},
    {"apev2", QT_TRANSLATE_NOOP("CommandsTab",
                                "APEv2: Monkey's Audio, Musepack, TAK...")},
};

enum Column { NAME,
              DEFAULT,
              TAKES,
              DESCRIPTION };

} // namespace

CommandsTab::CommandsTab(madrip_ctx *ctx, const madrip_config *config,
                         QWidget *parent)
    : QWidget(parent), ctx_(ctx), list_(new QListWidget),
      remove_(new QPushButton(tr("Remove"))), form_(new QWidget),
      name_(new QLineEdit), description_(new QLineEdit),
      encode_(new QLineEdit), extension_(new QLineEdit),
      lossless_(new QCheckBox(tr("Its files keep the audio exactly"))),
      changesInput_(new QCheckBox(tr("It changes %input%: give it a copy "
                                     "of its own"))),
      input_(new QComboBox), tags_(new QComboBox),
      options_(new QTableWidget(0, 4)), optionType_(new QWidget),
      type_(new QComboBox), min_(new QSpinBox), max_(new QSpinBox),
      choices_(new QLineEdit), range_(new QWidget)
{
    /* The file's commands, in its order. */
    for (size_t i = 0; const char *sec = madrip_config_section_at(config, i);
         i++) {
        QString section = str(sec);
        if (!section.startsWith(QLatin1String("command."),
                                Qt::CaseInsensitive))
            continue;
        Command c;
        c.name = c.original = section.mid(8).toLower();
        QByteArray s = section.toUtf8();
        const char *key, *value;
        for (size_t k = 0;
             madrip_config_entry_at(config, s.constData(), k, &key, &value,
                                    nullptr);
             k++) {
            QString kk = str(key).toLower(), v = str(value);
            if (kk == QLatin1String("encode"))
                c.encode = v;
            else if (kk == QLatin1String("description"))
                c.description = v;
            else if (kk == QLatin1String("extension"))
                c.extension = v;
            else if (kk == QLatin1String("input"))
                c.input = v.toLower() == QLatin1String("raw")
                              ? QStringLiteral("raw")
                              : QString();
            else if (kk == QLatin1String("tags"))
                c.tags = v.toLower() == QLatin1String("auto") ? QString()
                                                              : v.toLower();
            else if (kk == QLatin1String("lossless")) {
                bool b = false;
                madrip_config_get_bool(config, s.constData(), key, &b);
                c.lossless = b;
            } else if (kk == QLatin1String("changes_input")) {
                bool b = false;
                madrip_config_get_bool(config, s.constData(), key, &b);
                c.changesInput = b;
            } else if (kk.startsWith(QLatin1String("option."))) {
                Option o = parseOption(kk.mid(7), v);
                bool found = false;
                for (Option &x : c.options)
                    if (x.name == o.name) {
                        x = o; /* given again: the last, as madrip has it */
                        found = true;
                    }
                if (!found)
                    c.options << o;
            }
        }
        if (file_.contains(c.name))
            continue; /* a section given twice: madrip's first */
        file_.insert(c.name, c);
        commands_ << c;
    }

    /* The list, Add and Remove under it. */
    auto *add = new QPushButton(tr("Add"));
    connect(add, &QPushButton::clicked, this, &CommandsTab::add);
    connect(remove_, &QPushButton::clicked, this, &CommandsTab::remove);
    auto *left = new QVBoxLayout;
    left->addWidget(list_, 1);
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(add);
    buttons->addWidget(remove_);
    left->addLayout(buttons);
    list_->setObjectName(QStringLiteral("commands"));
    for (const Command &c : commands_)
        list_->addItem(c.name);
    connect(list_, &QListWidget::currentRowChanged, this,
            [this](int row) {
                if (loading_)
                    return;
                store();
                showCommand(row);
            });

    /* The chosen command. */
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    encode_->setFont(mono);
    name_->setObjectName(QStringLiteral("command/name"));
    description_->setObjectName(QStringLiteral("command/description"));
    encode_->setObjectName(QStringLiteral("command/encode"));
    extension_->setObjectName(QStringLiteral("command/extension"));
    lossless_->setObjectName(QStringLiteral("command/lossless"));
    changesInput_->setObjectName(QStringLiteral("command/changes_input"));
    changesInput_->setToolTip(
        tr("The commands that read %input% share one temporary WAV file, "
           "which madrip writes once for each track. A command that "
           "changes or removes the file it reads would spoil it for the "
           "others: this gives it a file of its own."));
    /* It matters only for a command that reads %input%. */
    connect(encode_, &QLineEdit::textChanged, this, [this](const QString &t) {
        changesInput_->setEnabled(
            t.contains(QLatin1String("%input%"), Qt::CaseInsensitive));
    });
    input_->setObjectName(QStringLiteral("command/input"));
    tags_->setObjectName(QStringLiteral("command/tags"));
    options_->setObjectName(QStringLiteral("command/options"));
    name_->setToolTip(tr("The format's name, as -f takes it: lower-case "
                         "letters, digits, '-' and '_'."));
    encode_->setPlaceholderText(
        tr("fdkaac --silent -m %vbr% -o %output% -"));
    input_->addItem(tr("WAV"), QString());
    input_->addItem(tr("Raw samples: 16-bit, little-endian, stereo"),
                    QStringLiteral("raw"));
    for (const TagKind &t : tagKinds)
        tags_->addItem(tr(t.label), QString::fromLatin1(t.value));
    tags_->setToolTip(tr("The tags madrip writes into the command's file, "
                         "and the front cover. Auto goes by the extension: "
                         "flac, m4a, mp3, ogg, opus, ape, wv and others; "
                         "any other gets only what the command writes."));

    options_->setHorizontalHeaderLabels(
        {tr("Name"), tr("Default"), tr("Type"), tr("Description")});
    /* The short ones as wide as what they hold, the description the rest,
     * as rows come and go. */
    for (int col = 0; col < DESCRIPTION; col++)
        options_->horizontalHeader()->setSectionResizeMode(
            col, QHeaderView::ResizeToContents);
    options_->horizontalHeader()->setSectionResizeMode(DESCRIPTION,
                                                       QHeaderView::Stretch);
    options_->verticalHeader()->hide();
    options_->setToolTip(tr("Each option is a field, %name%, in the "
                            "command, whose value is set on the Formats "
                            "tab: its default here, and what it takes."));
    options_->setSelectionBehavior(QAbstractItemView::SelectRows);
    options_->setSelectionMode(QAbstractItemView::SingleSelection);

    /* The chosen option's type: any text, a number from Min to Max, or
     * one of the choices. */
    type_->setObjectName(QStringLiteral("command/option-type"));
    min_->setObjectName(QStringLiteral("command/option-min"));
    max_->setObjectName(QStringLiteral("command/option-max"));
    choices_->setObjectName(QStringLiteral("command/option-choices"));
    type_->addItem(tr("Any text"), QStringLiteral("text"));
    type_->addItem(tr("Number"), QStringLiteral("number"));
    type_->addItem(tr("Choice"), QStringLiteral("choice"));
    for (QSpinBox *b : {min_, max_})
        b->setRange(-1000000, 1000000);
    choices_->setPlaceholderText(tr("fast, medium, slow"));
    auto *rangeLayout = new QHBoxLayout(range_);
    rangeLayout->setContentsMargins(0, 0, 0, 0);
    rangeLayout->addWidget(new QLabel(tr("From")));
    rangeLayout->addWidget(min_);
    rangeLayout->addWidget(new QLabel(tr("to")));
    rangeLayout->addWidget(max_);
    rangeLayout->addStretch();
    auto *typeLayout = new QHBoxLayout(optionType_);
    typeLayout->setContentsMargins(0, 0, 0, 0);
    typeLayout->addWidget(new QLabel(tr("Type:")));
    typeLayout->addWidget(type_);
    typeLayout->addWidget(range_);
    typeLayout->addWidget(choices_, 1);
    connect(type_, &QComboBox::currentIndexChanged, this, [this] {
        range_->setVisible(type_->currentData() == QLatin1String("number"));
        choices_->setVisible(type_->currentData() == QLatin1String("choice"));
        storeOptionType();
    });
    connect(min_, &QSpinBox::valueChanged, this,
            &CommandsTab::storeOptionType);
    connect(max_, &QSpinBox::valueChanged, this,
            &CommandsTab::storeOptionType);
    connect(choices_, &QLineEdit::textEdited, this,
            &CommandsTab::storeOptionType);
    connect(options_, &QTableWidget::currentCellChanged, this,
            [this](int row) { showOptionType(row); });
    showOptionType(-1);
    auto *addOption = new QPushButton(tr("Add option"));
    auto *removeOption = new QPushButton(tr("Remove option"));
    connect(addOption, &QPushButton::clicked, this, &CommandsTab::addOption);
    connect(removeOption, &QPushButton::clicked, this,
            &CommandsTab::removeOption);
    auto *optionButtons = new QHBoxLayout;
    optionButtons->addWidget(addOption);
    optionButtons->addWidget(removeOption);
    optionButtons->addStretch();

    auto *help = new QLabel(tr(
        "<p>The command runs for each track: no shell, its arguments parted "
        "where it has spaces. It gets the track as a WAV file on its "
        "standard input, or in the file <b>%input%</b>; its file is what it "
        "writes to its standard output, or to <b>%output%</b>. "
        "<b>%cover%</b> is the front cover, <b>%title%</b> and the other "
        "tags the track's, <b>%name%</b> an option's value; <b>[...]</b> is "
        "left out when a field in it is not there, <b>'...'</b> keeps "
        "spaces in one argument.</p>"));
    help->setWordWrap(true);
    /* As tall as its lines, not a share of the form's height. */
    help->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    help->setContentsMargins(0, 4, 0, 0);

    auto *form = new QFormLayout;
    form->addRow(tr("Name:"), name_);
    form->addRow(tr("Description:"), description_);
    form->addRow(tr("Command:"), encode_);
    form->addRow(tr("Extension:"), extension_);
    form->addRow(tr("Lossless:"), lossless_);
    form->addRow(tr("Input:"), input_);
    form->addRow(tr("Changes input:"), changesInput_);
    form->addRow(tr("Tags:"), tags_);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto *right = new QVBoxLayout(form_);
    right->setContentsMargins(0, 0, 0, 0);
    right->addLayout(form);
    right->addWidget(new QLabel(tr("Options:")));
    right->addWidget(options_, 1);
    right->addWidget(optionType_);
    right->addLayout(optionButtons);
    right->addWidget(help);

    auto *intro = new QLabel(tr(
        "Any encoder with a command line can be a format: madrip runs it "
        "for each track. A command saved here is a format at once (Output); "
        "its options are on the Formats tab when Settings opens again."));
    intro->setWordWrap(true);
    auto *h = new QHBoxLayout;
    h->addLayout(left, 1);
    /* Scrolled where the window is short: no field squashed. */
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(form_);
    /* The tab's own background, not a panel's. */
    form_->setAutoFillBackground(false);
    scroll->viewport()->setAutoFillBackground(false);
    options_->setMinimumHeight(options_->fontMetrics().lineSpacing() * 6);
    h->addWidget(scroll, 3);
    auto *v = new QVBoxLayout(this);
    v->addWidget(intro);
    v->addLayout(h, 1);

    /* The list follows the name and extension as they are typed. */
    connect(name_, &QLineEdit::textEdited, this, [this](const QString &t) {
        if (current_ >= 0 && list_->item(current_)) {
            list_->item(current_)->setText(t.trimmed());
            store();
            emit namesChanged();
        }
    });
    connect(extension_, &QLineEdit::textEdited, this, [this] {
        store();
        emit namesChanged();
    });
    connect(encode_, &QLineEdit::textEdited, this, [this](const QString &t) {
        /* "NAME, with PROGRAM", as madrip says it, till one is given. */
        description_->setPlaceholderText(
            name_->text().trimmed().isEmpty()
                ? QString()
                : tr("%1, with %2")
                      .arg(name_->text().trimmed(),
                           t.trimmed().section(QLatin1Char(' '), 0, 0)));
    });

    if (!commands_.isEmpty())
        list_->setCurrentRow(0);
    else
        showCommand(-1);
}

QString CommandsTab::optionValue(const Option &o)
{
    QString v = o.fallback.trimmed();
    if (!o.takes.trimmed().isEmpty())
        v += QStringLiteral(" (%1)").arg(o.takes.trimmed());
    if (!o.description.trimmed().isEmpty())
        v += QStringLiteral(": ") + o.description.trimmed();
    return v;
}

/* "5 (1 to 5): VBR mode" as its parts, as command.c reads them. */
CommandsTab::Option CommandsTab::parseOption(const QString &name,
                                             const QString &value)
{
    Option o;
    o.name = name;
    QString v = value.trimmed();
    int end = 0;
    while (end < v.size() && v[end] != QLatin1Char(' ') &&
           v[end] != QLatin1Char(':'))
        end++;
    o.fallback = v.left(end);
    v = v.mid(end).trimmed();
    if (v.startsWith(QLatin1Char('('))) {
        int close = v.indexOf(QLatin1Char(')'));
        if (close < 0)
            close = v.size();
        o.takes = v.mid(1, close - 1).trimmed();
        v = v.mid(close + 1).trimmed();
    }
    if (v.startsWith(QLatin1Char(':')))
        v = v.mid(1);
    o.description = v.trimmed();
    return o;
}

/* Whether @value is one @o takes: in its range, one of its words, or any
 * text. */
bool CommandsTab::fits(const Option &o, const QString &value)
{
    QString takes = o.takes.trimmed();
    if (takes.isEmpty())
        return true;
    if (takes.contains(QLatin1Char('|')))
        return takes.split(QLatin1Char('|')).contains(value);
    QStringList range = takes.split(QStringLiteral(" to "));
    bool a, b, c;
    long lo = range.value(0).trimmed().toLong(&a);
    long hi = range.value(1).trimmed().toLong(&b);
    long n = value.trimmed().toLong(&c);
    return range.size() == 2 && a && b && c && n >= lo && n <= hi;
}

void CommandsTab::showCommand(int index)
{
    loading_ = true;
    current_ = index;
    bool any = index >= 0 && index < commands_.size();
    form_->setEnabled(any);
    remove_->setEnabled(any);
    Command none;
    const Command &c = any ? commands_[index] : none;
    name_->setText(c.name);
    description_->setText(c.description);
    encode_->setText(c.encode);
    extension_->setText(c.extension);
    extension_->setPlaceholderText(c.name);
    lossless_->setChecked(c.lossless);
    changesInput_->setChecked(c.changesInput);
    changesInput_->setEnabled(
        c.encode.contains(QLatin1String("%input%"), Qt::CaseInsensitive));
    input_->setCurrentIndex(qMax(0, input_->findData(c.input)));
    tags_->setCurrentIndex(qMax(0, tags_->findData(c.tags)));
    options_->setRowCount(0);
    for (const Option &o : c.options) {
        int r = options_->rowCount();
        options_->insertRow(r);
        options_->setItem(r, NAME, new QTableWidgetItem(o.name));
        options_->setItem(r, DEFAULT, new QTableWidgetItem(o.fallback));
        auto *takes = new QTableWidgetItem(takesSummary(o.takes));
        takes->setData(Qt::UserRole, o.takes);
        takes->setFlags(takes->flags() & ~Qt::ItemIsEditable);
        options_->setItem(r, TAKES, takes);
        options_->setItem(r, DESCRIPTION,
                          new QTableWidgetItem(o.description));
    }
    Q_EMIT encode_->textEdited(c.encode); /* its placeholder */
    loading_ = false;
}

void CommandsTab::store()
{
    if (loading_ || current_ < 0 || current_ >= commands_.size())
        return;
    Command &c = commands_[current_];
    c.name = name_->text().trimmed();
    c.description = description_->text().trimmed();
    c.encode = encode_->text().trimmed();
    c.extension = extension_->text().trimmed();
    c.lossless = lossless_->isChecked();
    c.changesInput = changesInput_->isChecked();
    c.input = input_->currentData().toString();
    c.tags = tags_->currentData().toString();
    c.options.clear();
    for (int r = 0; r < options_->rowCount(); r++) {
        auto text = [&](int col) {
            QTableWidgetItem *it = options_->item(r, col);
            return it ? it->text().trimmed() : QString();
        };
        QTableWidgetItem *t = options_->item(r, TAKES);
        Option o{text(NAME).toLower(), text(DEFAULT),
                 t ? t->data(Qt::UserRole).toString() : QString(),
                 text(DESCRIPTION)};
        if (o.name.isEmpty() && o.fallback.isEmpty() && o.takes.isEmpty() &&
            o.description.isEmpty())
            continue; /* a row added and left empty */
        c.options << o;
    }
    extension_->setPlaceholderText(c.name);
}

void CommandsTab::add()
{
    store();
    /* "command", "command-2"...: a name no command has. */
    QString name = QStringLiteral("command");
    for (int n = 2;; n++) {
        bool taken = false;
        for (const Command &c : commands_)
            taken = taken || c.name == name;
        if (!taken)
            break;
        name = QStringLiteral("command-%1").arg(n);
    }
    Command c;
    c.name = name;
    commands_ << c;
    list_->addItem(name);
    list_->setCurrentRow(list_->count() - 1);
    name_->setFocus();
    name_->selectAll();
    emit namesChanged();
}

void CommandsTab::remove()
{
    int row = list_->currentRow();
    if (row < 0 || row >= commands_.size())
        return;
    loading_ = true;
    commands_.remove(row);
    delete list_->takeItem(row);
    loading_ = false;
    current_ = -1;
    int next = qMin(row, list_->count() - 1);
    list_->setCurrentRow(next);
    showCommand(next);
    emit namesChanged();
}

void CommandsTab::addOption()
{
    int r = options_->rowCount();
    options_->insertRow(r);
    for (int col = 0; col < 4; col++)
        options_->setItem(r, col, new QTableWidgetItem);
    options_->item(r, TAKES)->setText(takesSummary(QString()));
    options_->item(r, TAKES)->setFlags(options_->item(r, TAKES)->flags() &
                                       ~Qt::ItemIsEditable);
    options_->setCurrentCell(r, NAME);
    options_->editItem(options_->item(r, NAME));
}

QString CommandsTab::takesSummary(const QString &takes)
{
    if (takes.trimmed().isEmpty())
        return tr("Any text");
    if (takes.contains(QLatin1Char('|')))
        return takes.split(QLatin1Char('|')).join(QStringLiteral(", "));
    return tr("%1 (a number)").arg(takes.trimmed());
}

void CommandsTab::showOptionType(int row)
{
    QTableWidgetItem *t = row >= 0 ? options_->item(row, TAKES) : nullptr;
    optionType_->setEnabled(t != nullptr);
    QString takes = t ? t->data(Qt::UserRole).toString().trimmed() : QString();
    optionLoading_ = true;
    QStringList range = takes.split(QStringLiteral(" to "));
    bool a = false, b = false;
    int lo = range.size() == 2 ? range[0].trimmed().toInt(&a) : 0;
    int hi = range.size() == 2 ? range[1].trimmed().toInt(&b) : 0;
    if (takes.contains(QLatin1Char('|'))) {
        type_->setCurrentIndex(type_->findData(QStringLiteral("choice")));
        choices_->setText(
            takes.split(QLatin1Char('|')).join(QStringLiteral(", ")));
    } else if (a && b) {
        type_->setCurrentIndex(type_->findData(QStringLiteral("number")));
        min_->setValue(lo);
        max_->setValue(hi);
    } else {
        type_->setCurrentIndex(type_->findData(QStringLiteral("text")));
        choices_->clear();
    }
    range_->setVisible(type_->currentData() == QLatin1String("number"));
    choices_->setVisible(type_->currentData() == QLatin1String("choice"));
    optionLoading_ = false;
}

void CommandsTab::storeOptionType()
{
    int row = options_->currentRow();
    QTableWidgetItem *t = row >= 0 ? options_->item(row, TAKES) : nullptr;
    if (optionLoading_ || !t)
        return;
    QString kind = type_->currentData().toString(), takes;
    if (kind == QLatin1String("number")) {
        takes = QStringLiteral("%1 to %2").arg(min_->value()).arg(max_->value());
    } else if (kind == QLatin1String("choice")) {
        QStringList words;
        for (const QString &w : choices_->text().split(QLatin1Char(',')))
            if (!w.trimmed().isEmpty())
                words << w.trimmed();
        /* One choice is no choice: two at least, as madrip reads them. */
        takes = words.join(QLatin1Char('|'));
        if (words.size() == 1)
            takes += QLatin1Char('|');
    }
    t->setData(Qt::UserRole, takes);
    t->setText(takesSummary(takes));
}

void CommandsTab::removeOption()
{
    int r = options_->currentRow();
    if (r >= 0)
        options_->removeRow(r);
    store();
}

void CommandsTab::select(int index, QWidget *focus)
{
    if (list_->currentRow() != index)
        list_->setCurrentRow(index);
    if (focus)
        focus->setFocus();
}

bool CommandsTab::check(QString *message)
{
    store();
    QSet<QString> names;
    for (int i = 0; i < commands_.size(); i++) {
        const Command &c = commands_[i];
        auto fail = [&](const QString &why, QWidget *focus) {
            *message = tr("Command %1: %2")
                           .arg(c.name.isEmpty() ? tr("(no name)") : c.name,
                                why);
            select(i, focus);
            return false;
        };
        static const QRegularExpression good(
            QStringLiteral("^[a-z0-9_-]{1,32}$"));
        if (!good.match(c.name).hasMatch())
            return fail(tr("a name is up to 32 lower-case letters, digits, "
                           "'-' and '_'"),
                        name_);
        if (names.contains(c.name))
            return fail(tr("another command has this name"), name_);
        names.insert(c.name);
        /* madrip's own formats: always there, whatever the commands. */
        if (madrip_encoder_find(nullptr, c.name.toUtf8().constData()))
            return fail(tr("%1 is one of madrip's own formats").arg(c.name),
                        name_);
        if (c.encode.isEmpty())
            return fail(tr("the command to run is not given"), encode_);
        if (c.options.size() > 16)
            return fail(tr("a command has at most 16 options"), options_);

        QByteArray section = ("command." + c.name).toUtf8();
        auto checkValue = [&](const QString &key, const QString &value,
                              QWidget *focus) {
            QByteArray k = key.toUtf8(), v = value.toUtf8();
            madrip_error err;
            if (madrip_config_check_value(ctx_, section.constData(),
                                          k.constData(), v.constData(),
                                          &err) == MADRIP_OK)
                return true;
            fail(QString::fromUtf8(err.message), focus);
            return false;
        };
        if (!checkValue(QStringLiteral("encode"), c.encode, encode_) ||
            (!c.extension.isEmpty() &&
             !checkValue(QStringLiteral("extension"), c.extension,
                         extension_)) ||
            (!c.tags.isEmpty() &&
             !checkValue(QStringLiteral("tags"), c.tags, tags_)))
            return false;
        QSet<QString> optionNames;
        for (const Option &o : c.options) {
            if (o.name.isEmpty())
                return fail(tr("an option has no name"), options_);
            if (optionNames.contains(o.name))
                return fail(tr("the option %1 is given twice").arg(o.name),
                            options_);
            optionNames.insert(o.name);
            if (o.takes.endsWith(QLatin1Char('|')))
                return fail(tr("the option %1 is a choice of one: give two "
                               "or more")
                                .arg(o.name),
                            options_);
            if (o.fallback.isEmpty() || o.fallback.contains(QLatin1Char(' ')))
                return fail(tr("the option %1's default is one word")
                                .arg(o.name),
                            options_);
            if (!checkValue(QStringLiteral("option.") + o.name,
                            optionValue(o), options_))
                return false;
        }
    }
    return true;
}

bool CommandsTab::owns(const QString &formatName) const
{
    auto it = file_.find(formatName);
    if (it == file_.end())
        return false;
    for (const Command &c : commands_)
        if (c.original == formatName)
            return !(c == *it);
    return true; /* removed */
}

QVector<CommandsTab::Name> CommandsTab::names() const
{
    QVector<Name> out;
    for (const Command &c : commands_)
        out.push_back({c.name, c.original,
                       c.extension.isEmpty() ? c.name : c.extension});
    return out;
}

QStringList CommandsTab::removed() const
{
    QStringList out;
    for (const QString &name : file_.keys()) {
        bool kept = false;
        for (const Command &c : commands_)
            kept = kept || c.original == name;
        if (!kept)
            out << name;
    }
    return out;
}

madrip_status CommandsTab::apply(madrip_config *config, madrip_error *err)
{
    store();
    madrip_status st = MADRIP_OK;
    /* Gone: the command and its options' values. */
    for (const QString &name : removed()) {
        if (st == MADRIP_OK)
            st = clear(config, QStringLiteral("command.") + name, err);
        if (st == MADRIP_OK)
            st = clear(config, QStringLiteral("format.") + name, err);
    }
    for (const Command &c : commands_) {
        if (st != MADRIP_OK)
            break;
        bool fromFile = !c.original.isEmpty();
        if (fromFile && c == file_.value(c.original))
            continue; /* as it was: the file's lines as they are */
        QString section = QStringLiteral("command.") + c.name;
        QString format = QStringLiteral("format.") + c.name;
        if (fromFile && c.original != c.name) {
            /* Renamed: the old section out, its options' values moved. */
            QString oldFormat = QStringLiteral("format.") + c.original;
            QByteArray of = oldFormat.toUtf8();
            for (const QString &k : keysOf(config, of)) {
                QByteArray kk = k.toUtf8();
                QString v = str(madrip_config_get(config, of.constData(),
                                                  kk.constData()));
                if (st == MADRIP_OK)
                    st = put(config, format, k, v, err);
            }
            if (st == MADRIP_OK)
                st = clear(config, oldFormat, err);
            if (st == MADRIP_OK)
                st = clear(config, QStringLiteral("command.") + c.original,
                           err);
        }
        auto set = [&](const char *key, const QString &value) {
            if (st == MADRIP_OK)
                st = put(config, section, QString::fromLatin1(key), value,
                         err);
        };
        auto orNull = [](const QString &s) {
            return s.isEmpty() ? QString() : s;
        };
        set("description", orNull(c.description));
        set("encode", c.encode);
        set("extension", orNull(c.extension));
        set("lossless", c.lossless ? QStringLiteral("true") : QString());
        set("changes_input",
            c.changesInput ? QStringLiteral("true") : QString());
        set("input", orNull(c.input));
        set("tags", orNull(c.tags));
        /* Options: those gone out, the others as they are now. */
        QByteArray sb = section.toUtf8();
        for (const QString &k : keysOf(config, sb)) {
            if (!k.startsWith(QLatin1String("option."), Qt::CaseInsensitive))
                continue;
            bool kept = false;
            for (const Option &o : c.options)
                kept = kept || o.name == k.mid(7).toLower();
            if (!kept && st == MADRIP_OK)
                st = put(config, section, k, QString(), err);
        }
        for (const Option &o : c.options)
            set(("option." + o.name).toUtf8().constData(), optionValue(o));
        /* A value [format.NAME] has for an option no more, or that it no
         * longer takes: out, so the file still reads. */
        QByteArray fb = format.toUtf8();
        for (const QString &k : keysOf(config, fb)) {
            QByteArray kk = k.toUtf8();
            QString v =
                str(madrip_config_get(config, fb.constData(), kk.constData()));
            bool keep = false;
            for (const Option &o : c.options)
                keep = keep || (o.name == k.toLower() && fits(o, v));
            if (!keep && st == MADRIP_OK)
                st = put(config, format, k, QString(), err);
        }
        if (st == MADRIP_OK && keysOf(config, fb).isEmpty())
            st = clear(config, format, err); /* its header, left empty */
    }
    return st;
}
