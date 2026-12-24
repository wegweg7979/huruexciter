#include "excengine.h"

#include <QByteArray>
#include <QProcessEnvironment>

#include <cmath>
#include <csignal>
#include <cstring>

#include "huruexciter_dsp.h"
#include "huruexciter_shared.h"

namespace {

constexpr int kFs = 48000;
constexpr int kBlock = 1024;
constexpr int kCh = 2;

struct Pink {
    float b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;

    float next(float white)
    {
        b0 = 0.99886f * b0 + white * 0.0555179f;
        b1 = 0.99332f * b1 + white * 0.0750759f;
        b2 = 0.96900f * b2 + white * 0.1538520f;
        b3 = 0.86650f * b3 + white * 0.3104856f;
        b4 = 0.55000f * b4 + white * 0.5329522f;
        b5 = -0.7616f * b5 - white * 0.0168980f;
        float out = (b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362f) * 0.11f;
        b6 = white * 0.115926f;
        return out;
    }
};

}  // namespace

ExcEngine::ExcEngine(QObject *parent) : QThread(parent) {}

ExcEngine::~ExcEngine() { stopEngine(); }

void ExcEngine::stopEngine()
{
    m_stop = true;
    if (isRunning()) {
        wait(2000);
        if (isRunning()) {
            terminate();
            wait(500);
        }
    }
}

void ExcEngine::run()
{
    if (m_stop) return;
    std::signal(SIGPIPE, SIG_IGN);
    char path[512];
    HxShared *sh = nullptr;
    if (hx_shared_default_path(path, sizeof(path)) == 0)
        sh = hx_shared_open(path, 1);

    auto stopPublishing = [&]() {
        if (!sh) return;
        unsigned ps = __atomic_load_n(&sh->pseq, __ATOMIC_RELAXED);
        __atomic_store_n(&sh->pseq, ps + 1, __ATOMIC_RELEASE);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        sh->running = 0;
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        __atomic_store_n(&sh->pseq, ps + 2, __ATOMIC_RELEASE);
        hx_shared_close(sh);
        sh = nullptr;
    };

    HxState st;
    if (hx_init(&st, kFs, kCh) != 0) {
        stopPublishing();
        emit playbackError(QStringLiteral("DSP init failed"));
        return;
    }
    HxPreset cur;
    hx_preset_default(&cur);
    unsigned lastSeq = 0;
    if (sh) {
        /* Sequence before the snapshot, so an update racing this initial
         * read is not mistaken for already-applied on the next block. */
        unsigned s = __atomic_load_n(&sh->seq, __ATOMIC_ACQUIRE);
        if (!(s & 1u) && hx_shared_read_params(sh, &cur)) {
            hx_apply(&st, &cur);
            lastSeq = s;
        }
    }

    const bool useFile = !m_source.isEmpty();

    // Source: ffmpeg decode pipe (looped) or generated pink noise.
    QProcess dec;
    if (useFile) {
        dec.start(QStringLiteral("ffmpeg"),
                  QStringList{QStringLiteral("-v"), QStringLiteral("error"),
                              QStringLiteral("-nostdin"), QStringLiteral("-stream_loop"),
                              QStringLiteral("-1"), QStringLiteral("-i"), m_source,
                              QStringLiteral("-f"), QStringLiteral("f32le"),
                              QStringLiteral("-acodec"), QStringLiteral("pcm_f32le"),
                              QStringLiteral("-ac"), QStringLiteral("2"),
                              QStringLiteral("-ar"), QString::number(kFs), QStringLiteral("-")});
        if (!dec.waitForStarted(3000)) {
            stopPublishing();
            emit playbackError(QStringLiteral("could not start ffmpeg (is it installed?)"));
            return;
        }
    }

    // Output: paplay raw, or discarded in "null" test mode.
    const QString playerEnv = QProcessEnvironment::systemEnvironment().value(
        QStringLiteral("HURUEXCITER_PLAYER"));
    const bool nullOut = playerEnv == QLatin1String("null");
    QProcess play;
    if (!nullOut) {
        QString prog = QStringLiteral("paplay");
        QStringList args{QStringLiteral("--raw"), QStringLiteral("--format=float32le"),
                         QStringLiteral("--rate=%1").arg(kFs),
                         QStringLiteral("--channels=2"),
                         QStringLiteral("--latency-msec=80"),
                         QStringLiteral("--stream-name=huruexciter-gui")};
        /* No trailing "-": paplay treats it as a literal filename on modern
         * PipeWire/PulseAudio and dies with "open(): No such file or
         * directory" before reading stdin. With no file argument it reads
         * raw audio from stdin as intended. */
        if (!playerEnv.isEmpty()) { /* test hook: a custom writer, no arguments */
            prog = playerEnv;
            args.clear();
        }
        play.start(prog, args);
        if (!play.waitForStarted(3000)) {
            if (useFile) { dec.kill(); dec.waitForFinished(500); }
            stopPublishing();
            emit playbackError(QStringLiteral("could not start %1").arg(prog));
            return;
        }
    }

    HxSpec specIn, specOut;
    hx_spec_init(&specIn, kFs);
    hx_spec_init(&specOut, kFs);
    float inBins[HX_BINS], outBins[HX_BINS];
    for (int b = 0; b < HX_BINS; ++b) { inBins[b] = -120.0f; outBins[b] = -120.0f; }

    float block[kBlock * kCh];
    float inMono[kBlock], outMono[kBlock];
    unsigned long long totalFrames = 0;
    bool stallDetected = false;
    Pink pink[2];
    unsigned rng = 0x1234567u;
    QByteArray pending;

    auto readBlockFromDecoder = [&]() -> bool {
        /* Pipes deliver arbitrary sizes: accumulate until a full block is
         * buffered before copying (a short read must never overrun pending).
         * A decoder that stays Running but starves (e.g. a chain restart
         * took the audio away mid-decode) must fail visibly instead of
         * spinning here forever with `playing` stuck and no status. */
        const int needBytes = kBlock * kCh * (int)sizeof(float);
        int stallMs = 0;
        while (pending.size() < needBytes) {
            QByteArray chunk = dec.read(needBytes - pending.size());
            if (chunk.isEmpty()) {
                if (m_stop) return false;
                if (dec.state() == QProcess::NotRunning) return false;
                if (!dec.waitForReadyRead(100)) {
                    /* ~3 s of silence from a still-Running decoder = wedged. */
                    if (++stallMs >= 30) { stallDetected = true; return false; }
                    continue;
                }
                stallMs = 0;
                chunk = dec.read(needBytes - pending.size());
                if (chunk.isEmpty()) continue;
            }
            stallMs = 0;
            pending.append(chunk);
        }
        std::memcpy(block, pending.constData(), (size_t)needBytes);
        pending.remove(0, needBytes);
        return true;
    };

    while (!m_stop) {
        // ---- params from the shared file ----
        if (sh) {
            unsigned s = __atomic_load_n(&sh->seq, __ATOMIC_ACQUIRE);
            if (s != lastSeq && !(s & 1u) && hx_shared_read_params(sh, &cur)) {
                hx_apply_rt(&st, &cur);
                lastSeq = s;
            }
        }

        // ---- source block ----
        if (useFile) {
            if (!readBlockFromDecoder()) break;
        } else {
            for (int i = 0; i < kBlock * kCh; ++i) {
                rng = rng * 1664525u + 1013904223u;
                float white = ((rng >> 8) * (1.0f / 16777216.0f)) * 2.0f - 1.0f;
                block[i] = pink[i & 1].next(white) * 0.45f;
            }
        }
        for (int i = 0; i < kBlock; ++i) inMono[i] = 0.5f * (block[2 * i] + block[2 * i + 1]);

        // ---- process ----
        hx_process(&st, block, kBlock);
        for (int i = 0; i < kBlock; ++i) outMono[i] = 0.5f * (block[2 * i] + block[2 * i + 1]);
        totalFrames += (unsigned long long)kBlock;

        hx_spec_push(&specIn, inMono, kBlock, inBins);
        hx_spec_push(&specOut, outMono, kBlock, outBins);

        // ---- publish spectrum/levels ----
        if (sh) {
            unsigned ps = __atomic_load_n(&sh->pseq, __ATOMIC_RELAXED);
            __atomic_store_n(&sh->pseq, ps + 1, __ATOMIC_RELEASE);
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
            sh->running = 1;
            sh->bypassed = 0;
            sh->frames = totalFrames;
            for (int c = 0; c < HX_MAX_CH; ++c) {
                sh->in_level_db[c] = st.in_level_db[c];
                sh->out_level_db[c] = st.out_level_db[c];
                sh->ax_level_db[c] = st.ax_level_db[c];
                sh->in_peak_db[c] = st.in_peak_db[c];
                sh->out_peak_db[c] = st.out_peak_db[c];
                sh->ax_peak_db[c] = st.ax_peak_db[c];
            }
            for (int b = 0; b < HX_BINS; ++b) {
                sh->in_bins_db[b] = inBins[b];
                sh->out_bins_db[b] = outBins[b];
            }
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
            __atomic_store_n(&sh->pseq, ps + 2, __ATOMIC_RELEASE);
        }

        // ---- output (blocking write paces the loop) ----
        if (!nullOut) {
            if (play.state() != QProcess::Running) break;
            const qint64 bytes = (qint64)kBlock * kCh * 4;
            if (play.write(reinterpret_cast<const char *>(block), bytes) < 0) break;
            if (!play.waitForBytesWritten(200) && play.state() != QProcess::Running) break;
        }
    }

    QString failText;
    if (!m_stop) {
        if (useFile && (dec.state() == QProcess::NotRunning || stallDetected)) {
            const QString err = QString::fromLocal8Bit(dec.readAllStandardError()).trimmed();
            const QString last = err.section(QLatin1Char('\n'), -1).trimmed();
            failText = last.isEmpty()
                ? QStringLiteral("could not decode %1").arg(m_source)
                : QStringLiteral("could not decode %1: %2").arg(m_source, last);
        } else {
            const QString err = QString::fromLocal8Bit(play.readAllStandardError()).trimmed();
            const QString last = err.section(QLatin1Char('\n'), -1).trimmed();
            failText = last.isEmpty()
                ? QStringLiteral("audio output stopped")
                : QStringLiteral("audio output stopped: %1").arg(last);
        }
    }

    if (useFile) {
        if (dec.state() != QProcess::NotRunning) dec.kill();
        dec.waitForFinished(500);
    }
    if (!nullOut) {
        play.closeWriteChannel();
        if (!play.waitForFinished(500)) play.kill();
    }
    stopPublishing();
    if (!failText.isEmpty()) emit playbackError(failText);
}
