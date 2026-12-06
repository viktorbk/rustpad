#include "ShortcutDialog.h"

#include "DialogFocus.h"
#include "editor_core/src/lib.rs.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPalette>
#include <QPushButton>
#include <QVBoxLayout>

ShortcutDialog::ShortcutDialog(const Choice &initial, std::function<QString(const Choice &)> problemWith, QWidget *parent)
    : QDialog(parent)
    , m_name(new QLineEdit(initial.name, this))
    , m_ctrl(new QCheckBox(tr("CTRL"), this))
    , m_alt(new QCheckBox(tr("ALT"), this))
    , m_shift(new QCheckBox(tr("SHIFT"), this))
    , m_key(new QComboBox(this))
    , m_problem(new QLabel(this))
    , m_problemWith(std::move(problemWith))
{
    setWindowTitle(tr("Shortcut"));
    setMinimumWidth(340);

    m_ctrl->setChecked(initial.ctrl);
    m_alt->setChecked(initial.alt);
    m_shift->setChecked(initial.shift);
    for (const editor_core::ShortcutKey &key : editor_core::shortcut_keys()) {
        m_key->addItem(QString::fromUtf8(key.name.data(), static_cast<qsizetype>(key.name.size())), key.code);
        if (key.code == initial.key)
            m_key->setCurrentIndex(m_key->count() - 1);
    }
    m_key->setMaxVisibleItems(16);

    auto *nameRow = new QHBoxLayout;
    nameRow->addWidget(new QLabel(tr("Name:"), this));
    nameRow->addWidget(m_name, 1);

    // As in Notepad++: CTRL above ALT, then "+ SHIFT + key" between the two.
    auto *keys = new QGridLayout;
    keys->addWidget(m_ctrl, 0, 0);
    keys->addWidget(m_alt, 2, 0);
    keys->addWidget(new QLabel(QStringLiteral("+"), this), 1, 1);
    keys->addWidget(m_shift, 1, 2);
    keys->addWidget(new QLabel(QStringLiteral("+"), this), 1, 3);
    keys->addWidget(m_key, 1, 4);
    keys->setColumnStretch(4, 1);

    auto *buttons = new QDialogButtonBox(this);
    m_ok = buttons->addButton(tr("OK"), QDialogButtonBox::AcceptRole);
    buttons->addButton(tr("Cancel"), QDialogButtonBox::RejectRole);
    buttons->setCenterButtons(true);
    m_ok->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    QPalette warning = m_problem->palette();
    warning.setColor(QPalette::WindowText, QColor(0xC0, 0x00, 0x00));
    m_problem->setPalette(warning);
    m_problem->setWordWrap(true);
    m_problem->setMinimumHeight(2 * m_problem->fontMetrics().lineSpacing());
    m_problem->setAlignment(Qt::AlignLeft | Qt::AlignTop);

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(nameRow);
    layout->addLayout(keys);
    layout->addWidget(buttons);
    layout->addWidget(m_problem);

    // The order the Tab key goes through them.
    setTabOrder(m_name, m_ctrl);
    setTabOrder(m_ctrl, m_alt);
    setTabOrder(m_alt, m_shift);
    setTabOrder(m_shift, m_key);
    setTabOrder(m_key, m_ok);

    connect(m_name, &QLineEdit::textChanged, this, [this] { refresh(); });
    for (QCheckBox *box : {m_ctrl, m_alt, m_shift})
        connect(box, &QCheckBox::toggled, this, [this] { refresh(); });
    connect(m_key, &QComboBox::currentIndexChanged, this, [this] { refresh(); });

    new DialogFocus(this);
    refresh();
}

ShortcutDialog::Choice ShortcutDialog::choice() const
{
    Choice choice;
    choice.name = m_name->text().trimmed();
    choice.ctrl = m_ctrl->isChecked();
    choice.alt = m_alt->isChecked();
    choice.shift = m_shift->isChecked();
    choice.key = m_key->currentData().toUInt();
    return choice;
}

void ShortcutDialog::refresh()
{
    const Choice current = choice();
    const QString problem = m_problemWith ? m_problemWith(current) : QString();
    m_problem->setText(problem);
    m_ok->setEnabled(!current.name.isEmpty() && problem.isEmpty());
}
