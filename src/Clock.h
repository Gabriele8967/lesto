#pragma once

#include <QElapsedTimer>

// Orologio monotono condiviso, in millisecondi con frazioni.
namespace Clock {
inline const QElapsedTimer &timer()
{
    static QElapsedTimer t = [] {
        QElapsedTimer e;
        e.start();
        return e;
    }();
    return t;
}
inline double nowMs() { return timer().nsecsElapsed() / 1e6; }
} // namespace Clock
