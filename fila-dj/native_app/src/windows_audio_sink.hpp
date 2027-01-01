#pragma once
#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSink>
#include <QObject>
#include <QString>
#include <atomic>
#include <functional>
#include <memory>

namespace djfila {

// Shared-mode event-driven Windows output. The worker opens the exact
// endpoint by ID and creates/releases every COM interface on that worker;
// no QAudioDevice COM pointer crosses apartments and QML never schedules pulls.
class WindowsAudioSink final : public QObject {
    Q_OBJECT
public:
    using Pull = std::function<qint64(char*,qint64)>;
    WindowsAudioSink(const QAudioDevice& device,const QAudioFormat& format);
    WindowsAudioSink(QString endpointId,const QAudioFormat& format);
    ~WindowsAudioSink() override;
    void setBufferSize(qsizetype bytes) noexcept { requestedBytes_=bytes; }
    void start(Pull pull,qint64 available);
    void stop();
    QtAudio::State state() const noexcept { return state_.load(std::memory_order_acquire); }
    QtAudio::Error error() const noexcept { return error_.load(std::memory_order_acquire); }
    QAudioFormat format() const { return format_; }
    qsizetype bufferSize() const noexcept { return actualBytes_.load(std::memory_order_relaxed); }
    quint64 underruns() const noexcept { return underruns_.load(std::memory_order_relaxed); }
    QString nativeErrorText() const;
    // Testable bounded packet filling: if an adapter gives a short read,
    // fill only its missing suffix with the correct PCM silence.
    static bool fillPacket(const Pull& pull,char* data,qsizetype frames,int frameBytes,bool unsigned8) noexcept;
signals:
    void stateChanged(QtAudio::State state);
private:
    struct Impl;
    void run(Pull pull);
    const QString endpointId_;
    const QAudioFormat format_;
    qsizetype requestedBytes_{};
    std::unique_ptr<Impl> impl_;
    std::atomic<QtAudio::State> state_{QtAudio::StoppedState};
    std::atomic<QtAudio::Error> error_{QtAudio::NoError};
    std::atomic<qsizetype> actualBytes_{};
    std::atomic<quint64> underruns_{};
    std::atomic<quint32> nativeError_{};
};
} // namespace djfila
