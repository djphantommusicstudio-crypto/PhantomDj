#include "threaded_audio_sink.hpp"
#include <QTimer>
#ifdef Q_OS_ANDROID
#include <QJniObject>
#endif

namespace djfila {

AudioSinkWorker::AudioSinkWorker() {
  context_=new QObject;
  context_->moveToThread(&thread_);
  thread_.setObjectName(QStringLiteral("PhantomAudioOutput"));
  QObject::connect(&thread_,&QThread::finished,context_,&QObject::deleteLater);
  thread_.start(QThread::HighPriority);
#ifdef Q_OS_ANDROID
  // Android permits an app to raise its own audio thread to audio priority
  // where supported. Failure leaves the thread usable at normal priority.
  invoke([] {
    QJniObject::callStaticMethod<void>("android/os/Process","setThreadPriority","(I)V",jint(-16));
  });
#endif
}

AudioSinkWorker::~AudioSinkWorker() {
  thread_.quit();
  thread_.wait();
}

void AudioSinkWorker::invoke(const std::function<void()>& work) {
  if (QThread::currentThread()==&thread_) work();
  else QMetaObject::invokeMethod(context_,work,Qt::BlockingQueuedConnection);
}

ThreadedAudioSink::ThreadedAudioSink(const QAudioDevice& device,const QAudioFormat& format)
    : device_(device),format_(format) {}
ThreadedAudioSink::~ThreadedAudioSink() { stop(); }

void ThreadedAudioSink::captureState() {
  // This runs only on the sink worker, after Qt's synchronous state/error
  // update has completed. The UI reads only the atomic cached values.
  if (!sink_) return;
  const auto error=sink_->error();
  const auto priorError=error_.exchange(error,std::memory_order_acq_rel);
  actualBytes_.store(sink_->bufferSize(),std::memory_order_relaxed);
  const auto state=sink_->state();
  const auto priorState=state_.exchange(state,std::memory_order_acq_rel);
  if (priorState!=state || priorError!=error) emit stateChanged(state);
}

void ThreadedAudioSink::destroySink() {
  if (sink_) {
    QObject::disconnect(sink_.get(),nullptr,sink_.get(),nullptr);
    sink_->stop();
    sink_.reset();
  }
  source_.reset();
  state_.store(QtAudio::StoppedState,std::memory_order_release);
  error_.store(QtAudio::NoError,std::memory_order_release);
  actualBytes_.store(0,std::memory_order_relaxed);
}

void ThreadedAudioSink::start(AudioWorkerPullDevice::Pull pull,qint64 available) {
  worker_.invoke([&] {
    destroySink();
    source_=std::make_unique<AudioWorkerPullDevice>(std::move(pull),available);
    sink_=std::make_unique<QAudioSink>(device_,format_);
    sink_->setBufferSize(requestedBytes_);
    QObject::connect(sink_.get(),&QAudioSink::stateChanged,sink_.get(),[this](QtAudio::State) {
      // Qt Android sets UnderrunError *after* emitting IdleState.
      // Capture the settled error/state without accessing Qt from the GUI.
      QTimer::singleShot(0,sink_.get(),[this]{ captureState(); });
    });
    sink_->start(source_.get());
    captureState();
  });
}

void ThreadedAudioSink::stop() {
  // Synchronous: no new render will start after this returns. The source
  // adapter and exclusive engine edits can then be stopped on the GUI.
  worker_.invoke([this]{ destroySink(); });
}

} // namespace djfila
