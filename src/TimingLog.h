#pragma once

#include <QJsonObject>
#include <QString>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

// Log locale delle durate in formato JSON Lines.
// Il thread grafico accoda soltanto: la scrittura su disco avviene in un
// thread dedicato, così un disco lento non rallenta la digitazione.
class TimingLog {
public:
    static TimingLog &instance();

    // Percorso del file; se vuoto si usa ~/.cache/lesto/timings.jsonl.
    void open(const QString &path = {});
    QString path() const { return m_path; }

    // Aggiunge un evento. "kind" identifica il tipo, il resto sono campi liberi.
    void record(const QString &kind, QJsonObject fields);

    // Svuota la coda (usato all'uscita e nei test).
    void flush();

    ~TimingLog();

private:
    TimingLog() = default;
    void run();

    QString m_path;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<QByteArray> m_queue;
    bool m_stop = false;
    bool m_writing = false;
    std::thread m_thread;
};
