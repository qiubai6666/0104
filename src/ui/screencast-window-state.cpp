#include "screencast-window-state.h"

#include <QHash>
#include <cmath>
#include <limits>

namespace {
constexpr int kVersion = 1;
constexpr int kEdgeMargin = 8;
constexpr int kNavigationGap = 8;
const QString kSchema = QStringLiteral("screencast-window-state");

struct SavedState {
    double clientWidthRatio = 0;
    double clientHeightRatio = 0;
    double xRatio = 0;
    double yRatio = 0;
    QString monitor;
};

bool validGeometry(const QRect &windowRect, const QSize &clientSize,
                   const QRect &workArea)
{
    return windowRect.width() > 0 && windowRect.height() > 0 &&
           clientSize.width() > 0 && clientSize.height() > 0 &&
           clientSize.width() <= windowRect.width() &&
           clientSize.height() <= windowRect.height() &&
           workArea.width() > 0 && workArea.height() > 0;
}

QRect availableBounds(const QRect &workArea, const QSize &navSize)
{
    if (navSize.width() < 0 || navSize.height() < 0) return {};
    const qint64 width = qint64(workArea.width()) - navSize.width() -
                         kNavigationGap - 2 * kEdgeMargin;
    const qint64 height = qint64(workArea.height()) - 2 * kEdgeMargin;
    const qint64 x = qint64(workArea.x()) + kEdgeMargin;
    const qint64 y = qint64(workArea.y()) + kEdgeMargin;
    if (width <= 0 || height <= 0 ||
        x + width - 1 > std::numeric_limits<int>::max() ||
        y + height - 1 > std::numeric_limits<int>::max())
        return {};
    return QRect(int(x), int(y), int(width), int(height));
}

QSize fittedOuterSize(const QRect &windowRect, const QSize &clientSize,
                     double maxClientWidth, double maxClientHeight)
{
    const double scale = qMin(maxClientWidth / clientSize.width(),
                              maxClientHeight / clientSize.height());
    if (!std::isfinite(scale) || scale <= 0) return {};
    // Both axes use the same scale; flooring keeps the outer frame in its bounds.
    const int width = int(std::floor(clientSize.width() * scale + 1e-9));
    const int height = int(std::floor(clientSize.height() * scale + 1e-9));
    if (width <= 0 || height <= 0) return {};
    return QSize(width + (windowRect.width() - clientSize.width()),
                 height + (windowRect.height() - clientSize.height()));
}

bool readNumber(const QVariantMap &map, const char *key, double &number)
{
    bool ok = false;
    number = map.value(QString::fromLatin1(key)).toDouble(&ok);
    return ok && std::isfinite(number);
}

bool readState(const QVariantMap &map, SavedState &state)
{
    bool versionOk = false;
    const int version = map.value(QStringLiteral("version")).toInt(&versionOk);
    if (!versionOk || version != kVersion ||
        map.value(QStringLiteral("version")).toDouble() != kVersion ||
        map.value(QStringLiteral("schema")).toString() != kSchema ||
        map.value(QStringLiteral("monitor")).metaType().id() != QMetaType::QString ||
        !readNumber(map, "clientWidthRatio", state.clientWidthRatio) ||
        !readNumber(map, "clientHeightRatio", state.clientHeightRatio) ||
        !readNumber(map, "xRatio", state.xRatio) ||
        !readNumber(map, "yRatio", state.yRatio))
        return false;
    if (state.clientWidthRatio <= 0 || state.clientHeightRatio <= 0 ||
        state.xRatio < 0 || state.xRatio > 1 ||
        state.yRatio < 0 || state.yRatio > 1)
        return false;
    state.monitor = map.value(QStringLiteral("monitor")).toString();
    return true;
}

QVariantMap toMap(const SavedState &state)
{
    return {{QStringLiteral("schema"), kSchema},
            {QStringLiteral("version"), kVersion},
            {QStringLiteral("clientWidthRatio"), state.clientWidthRatio},
            {QStringLiteral("clientHeightRatio"), state.clientHeightRatio},
            {QStringLiteral("xRatio"), state.xRatio},
            {QStringLiteral("yRatio"), state.yRatio},
            {QStringLiteral("monitor"), state.monitor}};
}

QHash<QString, QVariantMap> &windowStates()
{
    // Layouts survive cast sessions, but are discarded when the application exits.
    static QHash<QString, QVariantMap> states;
    return states;
}

QString stateKey(const QString &deviceSerial, bool landscape)
{
    const QString serial = deviceSerial.trimmed();
    if (serial.isEmpty()) return {};
    return serial +
           (landscape ? QStringLiteral("/landscape") : QStringLiteral("/portrait"));
}
}

QRect ScreenCastWindowState::initialRect(const QRect &windowRect, const QSize &clientSize,
                                       const QRect &workArea, const QSize &navSize)
{
    if (!validGeometry(windowRect, clientSize, workArea)) return windowRect;
    const QRect bounds = availableBounds(workArea, navSize);
    if (!bounds.isValid()) return {};
    const int frameWidth = windowRect.width() - clientSize.width();
    const int frameHeight = windowRect.height() - clientSize.height();
    const double heightRatio = clientSize.height() > clientSize.width() ? 0.85 : 0.7;
    const QSize size = fittedOuterSize(windowRect, clientSize,
        qMin(double(bounds.width()), std::floor(workArea.width() * 0.4)) - frameWidth,
        qMin(double(bounds.height()), std::floor(workArea.height() * heightRatio)) - frameHeight);
    if (!size.isValid() || size.isEmpty()) return {};
    const qint64 centeredX = qint64(workArea.x()) + (workArea.width() - size.width()) / 2;
    const int x = int(qBound(qint64(bounds.x()), centeredX,
                             qint64(bounds.x()) + bounds.width() - size.width()));
    return QRect(x,
                 bounds.y() + (bounds.height() - size.height()) / 2, size.width(), size.height());
}

QRect ScreenCastWindowState::restoreRect(const QRect &windowRect, const QSize &clientSize,
                                       const QRect &workArea, const QSize &navSize,
                                       const QVariantMap &saved)
{
    SavedState state;
    if (!validGeometry(windowRect, clientSize, workArea) || !readState(saved, state))
        return {};
    const QRect bounds = availableBounds(workArea, navSize);
    if (!bounds.isValid()) return {};
    const int frameWidth = windowRect.width() - clientSize.width();
    const int frameHeight = windowRect.height() - clientSize.height();
    const QSize size = fittedOuterSize(windowRect, clientSize,
        qMin(double(bounds.width() - frameWidth), state.clientWidthRatio * workArea.width()),
        qMin(double(bounds.height() - frameHeight), state.clientHeightRatio * workArea.height()));
    if (!size.isValid() || size.isEmpty()) return {};
    // Keep the capture coordinate range intact, then clamp for navigation space.
    const qint64 x = qint64(workArea.x()) + qRound64(
        state.xRatio * qMax(0, workArea.width() - size.width()));
    const qint64 y = qint64(workArea.y()) + qRound64(
        state.yRatio * qMax(0, workArea.height() - size.height()));
    return QRect(int(qBound(qint64(bounds.x()), x,
                            qint64(bounds.x()) + bounds.width() - size.width())),
                 int(qBound(qint64(bounds.y()), y,
                            qint64(bounds.y()) + bounds.height() - size.height())), size.width(), size.height());
}

QVariantMap ScreenCastWindowState::capture(const QRect &windowRect, const QSize &clientSize,
                                         const QRect &workArea, const QString &monitorName)
{
    if (!validGeometry(windowRect, clientSize, workArea)) return {};
    SavedState state;
    state.clientWidthRatio = double(clientSize.width()) / workArea.width();
    state.clientHeightRatio = double(clientSize.height()) / workArea.height();
    const int travelX = qMax(0, workArea.width() - windowRect.width());
    const int travelY = qMax(0, workArea.height() - windowRect.height());
    state.xRatio = travelX ? qBound(0.0,
        (double(windowRect.x()) - workArea.x()) / travelX, 1.0) : 0;
    state.yRatio = travelY ? qBound(0.0,
        (double(windowRect.y()) - workArea.y()) / travelY, 1.0) : 0;
    state.monitor = monitorName;
    return toMap(state);
}

QVariantMap ScreenCastWindowState::load(const QString &deviceSerial, bool landscape)
{
    const QString key = stateKey(deviceSerial, landscape);
    if (key.isEmpty()) return {};
    SavedState state;
    const QVariantMap saved = windowStates().value(key);
    return readState(saved, state) ? toMap(state) : QVariantMap();
}

void ScreenCastWindowState::save(const QString &deviceSerial, bool landscape,
                                const QVariantMap &saved)
{
    const QString key = stateKey(deviceSerial, landscape);
    SavedState state;
    if (key.isEmpty() || !readState(saved, state)) return;
    windowStates().insert(key, toMap(state));
}
