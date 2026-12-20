#include "TimingLog.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QStandardPaths>

TimingLog &TimingLog::instance()
{
    static TimingLog log;
    return log;
}

void TimingLog::open(const QString &path)
{
    if (m_thread.joinable())
        return;
    m_path = path;
    if (m_path.isEmpty()) {
        QString base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
        m_path = base + "/lesto/timings.jsonl";
    }
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    m_thread = std::thread([this] { run(); });
}

void TimingLog::record(const QString &kind, QJsonObject fields)
{
    if (!m_thread.joinable())
        return;
    fields.insert("kind", kind);
    fields.insert("t", QDateTime::currentDateTime().toString(Qt::ISODateWithMs));
    QByteArray line = QJsonDocument(fields).toJson(QJsonDocument::Compact);
    line.append('\n');
    {
        std::lock_guard lock(m_mutex);
        m_queue.push_back(std::move(line));
    }
    m_cv.notify_one();
}

void TimingLog::flush()
{
    std::unique_lock lock(m_mutex);
    m_cv.notify_one();
    m_cv.wait(lock, [this] { return m_queue.empty() && !m_writing; });
}

TimingLog::~TimingLog()
{
    if (!m_thread.joinable())
        return;
    {
        std::lock_guard lock(m_mutex);
        m_stop = true;
    }
    m_cv.notify_all();
    m_thread.join();
}

void TimingLog::run()
{
    QFile file(m_path);
    if (!file.open(QIODevice::Append | QIODevice::WriteOnly))
        return;
    std::unique_lock lock(m_mutex);
    for (;;) {
        m_cv.wait(lock, [this] { return m_stop || !m_queue.empty(); });
        std::deque<QByteArray> batch;
        batch.swap(m_queue);
        m_writing = true;
        lock.unlock();
        for (const QByteArray &line : batch)
            file.write(line);
        file.flush();
        lock.lock();
        m_writing = false;
        m_cv.notify_all();
        if (m_stop && m_queue.empty())
            return;
    }
}
