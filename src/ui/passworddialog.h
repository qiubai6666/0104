#ifndef PASSWORDDIALOG_H
#define PASSWORDDIALOG_H

#include <QDialog>
#include <QString>

class QLabel;
class QLineEdit;
class QPushButton;
class QShowEvent;

// 启动时的本地密码校验。界面和校验实现见 passworddialog.cpp。
class PasswordDialog : public QDialog
{
    Q_OBJECT

public:
    explicit PasswordDialog(QWidget *parent = nullptr);

public slots:
    void finishPreparation(bool success);
    void reject() override;

signals:
    void passwordVerified();

protected:
    void showEvent(QShowEvent *event) override;

private slots:
    void onOkClicked();

private:
    enum class State { AwaitingPassword, Preparing, Finished };

    void setupUI();
    void showError(const QString &message);
    void shakeAnimation();

    QLineEdit *passwordEdit = nullptr;
    QLabel *errorLabel = nullptr;
    QPushButton *okButton = nullptr;
    QPushButton *cancelButton = nullptr;
    QString correctPassword;
    int attemptCount = 0;
    State state = State::AwaitingPassword;
};

#endif // PASSWORDDIALOG_H
