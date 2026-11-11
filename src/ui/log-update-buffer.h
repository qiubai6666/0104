#ifndef LOG_UPDATE_BUFFER_H
#define LOG_UPDATE_BUFFER_H

#include <QPlainTextEdit>
#include <QScrollBar>
#include <QTextCursor>
#include <QTimer>

// Keep structured document edits immediate; batch only plain text and following
// the last line so a burst of process output does not scroll once per message.
class LogUpdateBuffer final : public QObject
{
public:
    explicit LogUpdateBuffer(QPlainTextEdit *log)
        : QObject(log), m_log(log), m_timer(this)
    {
        m_timer.setObjectName(QStringLiteral("logUpdateTimer"));
        m_timer.setSingleShot(true);
        m_timer.setTimerType(Qt::PreciseTimer);
        m_timer.setInterval(50);
        connect(&m_timer, &QTimer::timeout, this, [this] { flush(); });
    }

    void append(const QString &text)
    {
        m_pending += text;
        if (!text.endsWith(QLatin1Char('\n'))) m_pending += QLatin1Char('\n');
        requestScroll();
    }

    void requestScroll()
    {
        if (!m_timer.isActive()) m_timer.start();
    }

    void flush()
    {
        m_timer.stop();
        QTextCursor cursor(m_log->document());
        cursor.movePosition(QTextCursor::End);
        if (!m_pending.isEmpty()) {
            cursor.beginEditBlock();
            cursor.insertText(m_pending);
            cursor.endEditBlock();
            m_pending.clear();
        }
        m_log->setTextCursor(cursor);
        m_log->verticalScrollBar()->setValue(m_log->verticalScrollBar()->maximum());
    }

    void discard()
    {
        m_timer.stop();
        m_pending.clear();
    }

private:
    QPlainTextEdit *m_log;
    QTimer m_timer;
    QString m_pending;
};

#endif // LOG_UPDATE_BUFFER_H
