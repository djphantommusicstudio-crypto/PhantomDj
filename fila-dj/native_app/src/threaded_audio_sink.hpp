#pragma once

#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSink>
#include <QIODevice>
#include <QMetaObject>
#include <QThread>
#include <QObject>
#include <atomic>
#include <functional>
#include <memory>
#include <utility>

namespace djfila {

// Qt 6.8 Android OpenSL ES posts bufferAvailable to the sink's QObject
// thread. Keep that event loop independent of QML, SQLite and media import.
// Only the worker accesses the underlying QAudioSink and pull QIODevice.
class AudioSinkWorker final {
public:
  AudioSinkWorker();
  ~AudioSinkWorker();
  AudioSinkWorker(const AudioSinkWorker&) = delete;
  AudioSinkWorker& operator=(const AudioSinkWorker&) = delete;

  // Lifecycle commands only; never called from the audio callback.
  void invoke(const std::function<void()>& work);
  QObject* context() const noexcept { return context_; }
private:
  QThread thread_;
  QObject* context_{};
};

// The sink-local device delegates only the real-time render operation.
// It does not call read()/open()/close() on the GUI-owned EngineAudioIoDevice.
class AudioWorkerPullDevice final : public QIODevice {
public:
  using Pull = std::function<qint64(char*,qint64)>;
  AudioWorkerPullDevice(Pull pull, qint64 available)
      : pull_(std::move(pull)), available_(available) {
    open(QIODevice::ReadOnly | QIODevice::Unbuffered);
  }
  bool isSequential() const override { return true; }
  bool atEnd() const override { return false; }
  qint64 bytesAvailable() const override {
    return QIODevice::bytesAvailable() + available_;
  }
protected:
  qint64 readData(char* data, qint64 len) override { return pull_(data,len); }
  qint64 writeData(const char*,qint64) override { return -1; }
private:
  Pull pull_;
  qint64 available_;
};

class ThreadedAudioSink final : public QObject {
  Q_OBJECT
public:
  ThreadedAudioSink(const QAudioDevice& device,const QAudioFormat& format);
  ~ThreadedAudioSink() override;
  void setBufferSize(qsizetype size) noexcept { requestedBytes_=size; }
  void start(AudioWorkerPullDevice::Pull pull, qint64 available);
  void stop();
  QtAudio::State state() const noexcept { return state_.load(std::memory_order_acquire); }
  QtAudio::Error error() const noexcept { return error_.load(std::memory_order_acquire); }
  QAudioFormat format() const { return format_; }
  qsizetype bufferSize() const noexcept { return actualBytes_.load(std::memory_order_relaxed); }
signals:
  void stateChanged(QtAudio::State state);
private:
  void captureState();
  void destroySink();
  const QAudioDevice device_;
  const QAudioFormat format_;
  qsizetype requestedBytes_{};
  AudioSinkWorker worker_;
  // Worker-thread only. Destroyed there synchronously before worker shutdown.
  std::unique_ptr<QAudioSink> sink_;
  std::unique_ptr<AudioWorkerPullDevice> source_;
  std::atomic<QtAudio::State> state_{QtAudio::StoppedState};
  std::atomic<QtAudio::Error> error_{QtAudio::NoError};
  std::atomic<qsizetype> actualBytes_{};
};

} // namespace djfila
