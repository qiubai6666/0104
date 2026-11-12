#ifndef APP_LOGGING_H
#define APP_LOGGING_H

#include <QLoggingCategory>

namespace AppLogging {
inline const QLoggingCategory &startup()
{
    static const QLoggingCategory category("orangetools.startup");
    return category;
}
inline const QLoggingCategory &resources()
{
    static const QLoggingCategory category("orangetools.resources");
    return category;
}
inline const QLoggingCategory &processes()
{
    static const QLoggingCategory category("orangetools.processes");
    return category;
}
inline const QLoggingCategory &monitoring()
{
    static const QLoggingCategory category("orangetools.monitoring", QtWarningMsg);
    return category;
}
inline const QLoggingCategory &configuration()
{
    static const QLoggingCategory category("orangetools.configuration");
    return category;
}
inline const QLoggingCategory &devices()
{
    static const QLoggingCategory category("orangetools.devices");
    return category;
}
inline const QLoggingCategory &userInterface()
{
    static const QLoggingCategory category("orangetools.ui");
    return category;
}
}

#endif
