#ifndef ROOTWINDOW_H
#define ROOTWINDOW_H
#include <QWidget>
#include <QTimer>
#include "rootplan.h"
class RootService;
class QLabel;
class QLineEdit;
class QComboBox;
class QPushButton;
class QProgressBar;
class QPlainTextEdit;
class QStackedWidget;

class RootWindow : public QWidget {
    Q_OBJECT
public:
    explicit RootWindow(QWidget *parent = nullptr);
    bool dismissOverlay();
protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void changeEvent(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
private:
    friend class RootTests;
    void setupUI();
    void applyTheme();
    void updateDevice();
    void updateActions();
    void loadCatalog();
    void refreshCatalog(bool silent);
    void applyCatalog(const QList<Root::Manager> &items);
    bool catalogPopupOpen() const;
    RootService *m_service;
    QStackedWidget *m_pages;
    QWidget *m_main, *m_logsPage, *m_keyPage;
    QLabel *m_device, *m_kernel, *m_mode, *m_filename, *m_status, *m_percent;
    QLineEdit *m_url, *m_key;
    QComboBox *m_managers;
    QPushButton *m_start, *m_cancel, *m_refresh, *m_detect, *m_keyButton, *m_output;
    QProgressBar *m_progress;
    QPlainTextEdit *m_logs;
    QList<Root::Manager> m_catalog;
    QList<Root::Manager> m_pendingCatalog;
    QTimer m_catalogTimer;
    QString m_superKey;
    bool m_catalogLoading = false, m_catalogSilent = false, m_catalogPending = false;
};
#endif
