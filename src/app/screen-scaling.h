#ifndef SCREEN_SCALING_H
#define SCREEN_SCALING_H

#include <QSize>
#include <QtGlobal>

class QGuiApplication;
class QScreen;

namespace ScreenScaling {

qreal factorForSize(const QSize &physicalSize);
void applyFactor(QScreen *screen, qreal factor);
// Call before QApplication, then install before constructing any windows.
void prepare();
void install(QGuiApplication &application);

}

#endif // SCREEN_SCALING_H
