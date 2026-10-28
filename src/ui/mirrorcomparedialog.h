#ifndef MIRRORCOMPAREDIALOG_H
#define MIRRORCOMPAREDIALOG_H

#include <QDialog>
#include <QFutureWatcher>
#include <QSharedPointer>
#include <QTimer>

#include "imagecompare.h"

class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QWidget;

class MirrorCompareDialog : public QDialog
{
    Q_OBJECT

public:
    explicit MirrorCompareDialog(QWidget *parent = nullptr);
    ~MirrorCompareDialog() override;

protected:
    void showEvent(QShowEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private slots:
    void startCompare();
    void cancelCompare();
    void onTaskFinished();
    void onProgressTick();
    void onPathChanged();

private:
    void setupUi();
    void setRunning(bool running);
    void setStatus(const QString &color, const QString &text);
    void showResult(const ImageCompare::Result &result);
    void clearResult();
    void chooseFile(bool first);
    void restoreSettings();
    void saveSettings() const;
    void updateStartState();
    void resizeToContent();
    QLineEdit *createHashField(QWidget *parent, const QString &objectName);
    QPushButton *createGhostButton(QWidget *parent, const QString &text, const QString &objectName);

    QFutureWatcher<ImageCompare::Result> *m_watcher = nullptr;
    QSharedPointer<ImageCompare::Control> m_control;
    QTimer *m_progressTimer = nullptr;
    bool m_running = false;
    bool m_placed = false;

    QLineEdit *m_pathA = nullptr;
    QLineEdit *m_pathB = nullptr;
    QPushButton *m_browseA = nullptr;
    QPushButton *m_browseB = nullptr;
    QLabel *m_status = nullptr;
    QLabel *m_sizeA = nullptr;
    QLabel *m_sizeB = nullptr;
    QLineEdit *m_shaA = nullptr;
    QLineEdit *m_shaB = nullptr;
    QLabel *m_diff = nullptr;
    QLabel *m_error = nullptr;
    QWidget *m_errorBox = nullptr;
    QWidget *m_progressRow = nullptr;
    QProgressBar *m_progress = nullptr;
    QLabel *m_progressText = nullptr;
    QLabel *m_progressValue = nullptr;
    QPushButton *m_start = nullptr;
    QPushButton *m_close = nullptr;
};

#endif  // MIRRORCOMPAREDIALOG_H
