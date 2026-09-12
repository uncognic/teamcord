#include "ui/LoginDialog.h"

#include "ui/Theme.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace tc {

LoginDialog::LoginDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Log In"));
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(6);

    errorLabel = new QLabel(this);
    errorLabel->setWordWrap(true);
    errorLabel->setStyleSheet(QStringLiteral("color: %1;").arg(theme::colors().dnd.name()));
    errorLabel->hide();
    layout->addWidget(errorLabel);

    layout->addWidget(new QLabel(tr("Paste the token of the account to log in with:"), this));

    field = new QLineEdit(this);
    field->setEchoMode(QLineEdit::Password);
    field->setPlaceholderText(tr("Token"));
    field->setMinimumWidth(320);
    layout->addWidget(field);

    rememberBox = new QCheckBox(tr("&Remember on this computer"), this);
    rememberBox->setChecked(true);
    rememberBox->setToolTip(tr("Keeps the token in the system keychain"));
    layout->addWidget(rememberBox);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    loginButton = buttons->button(QDialogButtonBox::Ok);
    loginButton->setText(tr("&Log In"));
    loginButton->setEnabled(false);
    layout->addWidget(buttons);

    connect(field, &QLineEdit::textChanged, this, [this] { loginButton->setEnabled(!token().isEmpty()); });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    setFixedSize(sizeHint());
}

void LoginDialog::setError(const QString &error)
{
    errorLabel->setText(error);
    errorLabel->setVisible(!error.isEmpty());
    setFixedSize(sizeHint());
}

QString LoginDialog::token() const
{
    // copied out of devtools it often comes with quotes around it
    QString t = field->text().trimmed();
    if (t.size() >= 2 && (t.front() == QLatin1Char('"') || t.front() == QLatin1Char('\'')) && t.back() == t.front())
        t = t.mid(1, t.size() - 2).trimmed();
    return t;
}

bool LoginDialog::remember() const
{
    return rememberBox->isChecked();
}

} // namespace tc
