#pragma once

#include <QDialog>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;

namespace tc {

// asks for the account token
class LoginDialog : public QDialog
{
    Q_OBJECT
public:
    explicit LoginDialog(QWidget *parent = nullptr);

    // shown above the field, e.g. why the last attempt failed
    void setError(const QString &error);
    QString token() const;
    bool remember() const;

private:
    QLineEdit *field;
    QCheckBox *rememberBox;
    QLabel *errorLabel;
    QPushButton *loginButton;
};

} // namespace tc
