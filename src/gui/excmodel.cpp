#include "excmodel.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTextStream>
#include <QUrl>

#include <cmath>
#include <cstring>

#include "excengine.h"

ExcModel::ExcModel(QObject *parent) : QObject(parent)
{
    for (int m = 0; m < HX_METER_COUNT; ++m)
        for (int c = 0; c < HX_MAX_CH; ++c) {
            m_level_db[m][c] = -120.0f;
            m_peak_db[m][c] = -120.0f;
        }
    hx_preset_default(&m_p);

    char path[512];
    if (hx_shared_default_path(path, sizeof(path)) == 0) {
        m_sharedPath = QString::fromLocal8Bit(path);
        m_sh = hx_shared_open(path, 1);
    }

    m_engine = new ExcEngine(this);
    connect(m_engine, &ExcEngine::playbackError, this, [this](const QString &message) {
        m_engineFailed = true;
        setStatus(QStringLiteral("playback failed: %1").arg(message));
    });
    connect(m_engine, &QThread::finished, this, [this]() {
        if (m_engine->isRunning()) return; /* stale event from a previous run */
        if (m_playing) {
            m_playing = false;
            emit playingChanged();
            if (!m_engineFailed)
                setStatus(QStringLiteral("playback stopped"));
        }
        m_engineFailed = false;
    });
    m_poll.setInterval(33);
    connect(&m_poll, &QTimer::timeout, this, &ExcModel::poll);
    m_poll.start();

    // Start from the repo's "vocal" preset when it is next to the model.
    if (hx_preset_path("vocal", path, sizeof(path)) == 0) {
        HxPreset p;
        char err[128];
        if (hx_preset_parse_file(path, &p, err, sizeof(err)) == 0) {
            m_p = p;
            m_loadedPreset = QStringLiteral("vocal");
        }
    }
    writeShared();

    m_chainPoll.setInterval(3000);
    connect(&m_chainPoll, &QTimer::timeout, this, &ExcModel::refreshChain);
    m_chainPoll.start();
    QTimer::singleShot(0, this, &ExcModel::refreshChain);
    refreshDevices();
}

ExcModel::~ExcModel()
{
    for (QProcess **slot : { &m_ctlProc, &m_devProc }) {
        QProcess *proc = *slot;
        if (!proc) continue;
        *slot = nullptr;
        proc->disconnect(this);
        proc->kill();
        proc->waitForFinished(500);
        delete proc;
    }
    if (m_engine) m_engine->stopEngine();
    if (m_sh) hx_shared_close(m_sh);
}

void ExcModel::setStatus(const QString &s)
{
    if (m_status == s) return;
    m_status = s;
    emit statusChanged();
}

double ExcModel::selectedLevel(int meter, int ch) const
{
    if (meter < 0 || meter >= HX_METER_COUNT || ch < 0 || ch >= HX_MAX_CH) return -120.0;
    return (double)m_level_db[meter][ch];
}

double ExcModel::selectedPeak(int meter, int ch) const
{
    if (meter < 0 || meter >= HX_METER_COUNT || ch < 0 || ch >= HX_MAX_CH) return -120.0;
    return (double)m_peak_db[meter][ch];
}

QString ExcModel::presetsDir(bool create) const
{
    QString base = qEnvironmentVariable("XDG_CONFIG_HOME");
    if (base.isEmpty()) base = QDir::homePath() + QStringLiteral("/.config");
    const QString dir = base + QStringLiteral("/huruexciter/presets");
    if (create) QDir().mkpath(dir);
    return dir;
}

QStringList ExcModel::presets() const
{
    QStringList out;
    const QStringList dirs = {
        QStringLiteral(HURUEXCITER_SOURCE_DIR "/presets"),
        presetsDir(false),
    };
    for (const QString &d : dirs) {
        const QFileInfoList files = QDir(d).entryInfoList(QStringList{QStringLiteral("*.exc")}, QDir::Files);
        for (const QFileInfo &fi : files) {
            if (!out.contains(fi.completeBaseName())) out << fi.completeBaseName();
        }
    }
    out.sort();
    return out;
}

QString ExcModel::sourceLabel() const
{
    if (m_source.isEmpty()) return QStringLiteral("test noise");
    return QFileInfo(m_source).fileName();
}

void ExcModel::snap()
{
    if (!m_editing) m_editBase = m_p;
}

void ExcModel::writeShared()
{
    if (m_sh) hx_shared_write_params(m_sh, &m_p);
}

void ExcModel::commit(bool history)
{
    if (history && !m_editing) {
        m_undo.push_back(m_editBase);
        m_redo.clear();
        emit historyChanged();
    }
    hx_preset_clamp(&m_p);
    writeShared();
    emit paramsChanged();
    emit levelsChanged();
}

void ExcModel::setRawPreset(const HxPreset &p, const QString &name)
{
    m_undo.clear();
    m_redo.clear();
    m_p = p;
    hx_preset_clamp(&m_p);
    m_loadedPreset = name;
    writeShared();
    emit paramsChanged();
    emit historyChanged();
    emit levelsChanged();
}

void ExcModel::beginEdit()
{
    if (m_editing) return;
    m_editing = true;
    m_editBase = m_p;
}

void ExcModel::endEdit()
{
    if (!m_editing) return;
    m_editing = false;
    if (std::memcmp(&m_editBase, &m_p, sizeof(HxPreset)) != 0) {
        m_undo.push_back(m_editBase);
        m_redo.clear();
        emit historyChanged();
    }
}

void ExcModel::undo()
{
    if (m_undo.empty()) return;
    m_redo.push_back(m_p);
    m_p = m_undo.back();
    m_undo.pop_back();
    hx_preset_clamp(&m_p);
    m_loadedPreset.clear();
    writeShared();
    emit paramsChanged();
    emit historyChanged();
    emit levelsChanged();
}

void ExcModel::redo()
{
    if (m_redo.empty()) return;
    m_undo.push_back(m_p);
    m_p = m_redo.back();
    m_redo.pop_back();
    hx_preset_clamp(&m_p);
    m_loadedPreset.clear();
    writeShared();
    emit paramsChanged();
    emit historyChanged();
    emit levelsChanged();
}

void ExcModel::setMode(int mode)
{
    if (mode < 0 || mode >= HX_MODE_COUNT) return;
    if (m_p.mode == mode) return;
    snap();
    m_p.mode = mode;
    m_loadedPreset.clear();
    commit(!m_editing);
}

void ExcModel::setMeterMode(int meter)
{
    if (meter < 0 || meter >= HX_METER_COUNT) return;
    if (m_p.meter == meter) return;
    snap();
    m_p.meter = meter;
    commit(!m_editing);
}

void ExcModel::setInputDb(double db)
{
    if (!std::isfinite(db) || (float)db == m_p.input_db) return;
    snap();
    m_p.input_db = (float)db;
    m_loadedPreset.clear();
    commit(!m_editing);
}

void ExcModel::setAxMix(double mix)
{
    if (!std::isfinite(mix) || (float)mix == m_p.ax_mix) return;
    snap();
    m_p.ax_mix = (float)mix;
    m_loadedPreset.clear();
    commit(!m_editing);
}

void ExcModel::setOutputDb(double db)
{
    if (!std::isfinite(db) || (float)db == m_p.output_db) return;
    snap();
    m_p.output_db = (float)db;
    m_loadedPreset.clear();
    commit(!m_editing);
}

void ExcModel::setNoise(double noise)
{
    if (!std::isfinite(noise) || (float)noise == m_p.noise) return;
    snap();
    m_p.noise = (float)noise;
    m_loadedPreset.clear();
    commit(!m_editing);
}

void ExcModel::setMainsHz(int hz)
{
    if (hz != 0 && hz != 50 && hz != 60) return;
    if (m_p.mains_hz == hz) return;
    snap();
    m_p.mains_hz = hz;
    m_loadedPreset.clear();
    commit(!m_editing);
}

/* ---- model tuning (the window's MODEL panel) -----------------------------
 * Same commit/undo/clear-loaded-preset pattern as the face controls; the
 * clamp in commit() applies the ranges and the split2 ordering rule. */

void ExcModel::setBands(int bands)
{
    if (bands < 1 || bands > 3) return;
    if (m_p.bands == bands) return;
    snap();
    m_p.bands = bands;
    m_loadedPreset.clear();
    commit(!m_editing);
}

void ExcModel::setSplitHz(double hz)
{
    if (!std::isfinite(hz) || (float)hz == m_p.split_hz) return;
    snap();
    m_p.split_hz = (float)hz;
    m_loadedPreset.clear();
    commit(!m_editing);
}

void ExcModel::setSplit2Hz(double hz)
{
    if (!std::isfinite(hz) || (float)hz == m_p.split2_hz) return;
    snap();
    m_p.split2_hz = (float)hz;
    m_loadedPreset.clear();
    commit(!m_editing);
}

void ExcModel::setMidMix(double mix)
{
    if (!std::isfinite(mix) || (float)mix == m_p.mid_mix) return;
    snap();
    m_p.mid_mix = (float)mix;
    m_loadedPreset.clear();
    commit(!m_editing);
}

void ExcModel::setHiMix(double mix)
{
    if (!std::isfinite(mix) || (float)mix == m_p.hi_mix) return;
    snap();
    m_p.hi_mix = (float)mix;
    m_loadedPreset.clear();
    commit(!m_editing);
}

void ExcModel::setStereo(int stereo)
{
    if (stereo < 0 || stereo >= HX_STEREO_COUNT) return;
    if (m_p.stereo == stereo) return;
    snap();
    m_p.stereo = stereo;
    m_loadedPreset.clear();
    commit(!m_editing);
}

void ExcModel::setLinearPhase(int on)
{
    if (on != 0 && on != 1) return;
    if (m_p.linear_phase == on) return;
    snap();
    m_p.linear_phase = on;
    m_loadedPreset.clear();
    commit(!m_editing);
}

void ExcModel::setDriveDb(double db)
{
    if (!std::isfinite(db) || (float)db == m_p.drive_db) return;
    snap();
    m_p.drive_db = (float)db;
    m_loadedPreset.clear();
    commit(!m_editing);
}

void ExcModel::setThreshDb(double db)
{
    if (!std::isfinite(db) || (float)db == m_p.thresh_db) return;
    snap();
    m_p.thresh_db = (float)db;
    m_loadedPreset.clear();
    commit(!m_editing);
}

void ExcModel::setLoDrive(double db)
{
    if (!std::isfinite(db) || (float)db == m_p.lo_drive) return;
    snap();
    m_p.lo_drive = (float)db;
    m_loadedPreset.clear();
    commit(!m_editing);
}

void ExcModel::setHiDrive(double db)
{
    if (!std::isfinite(db) || (float)db == m_p.hi_drive) return;
    snap();
    m_p.hi_drive = (float)db;
    m_loadedPreset.clear();
    commit(!m_editing);
}

void ExcModel::setMidDrive(double db)
{
    if (!std::isfinite(db) || (float)db == m_p.mid_drive) return;
    snap();
    m_p.mid_drive = (float)db;
    m_loadedPreset.clear();
    commit(!m_editing);
}

void ExcModel::setLoThresh(double db)
{
    if (!std::isfinite(db) || (float)db == m_p.lo_thresh) return;
    snap();
    m_p.lo_thresh = (float)db;
    m_loadedPreset.clear();
    commit(!m_editing);
}

void ExcModel::setHiThresh(double db)
{
    if (!std::isfinite(db) || (float)db == m_p.hi_thresh) return;
    snap();
    m_p.hi_thresh = (float)db;
    m_loadedPreset.clear();
    commit(!m_editing);
}

void ExcModel::setMidThresh(double db)
{
    if (!std::isfinite(db) || (float)db == m_p.mid_thresh) return;
    snap();
    m_p.mid_thresh = (float)db;
    m_loadedPreset.clear();
    commit(!m_editing);
}

void ExcModel::resetBandDrive(int band)
{
    switch (band) {
    case 0: if (m_p.lo_drive == HX_DRIVE_INHERIT) return; break;
    case 1: if (m_p.mid_drive == HX_DRIVE_INHERIT) return; break;
    case 2: if (m_p.hi_drive == HX_DRIVE_INHERIT) return; break;
    default: return;
    }
    snap();
    if (band == 0) m_p.lo_drive = HX_DRIVE_INHERIT;
    else if (band == 1) m_p.mid_drive = HX_DRIVE_INHERIT;
    else m_p.hi_drive = HX_DRIVE_INHERIT;
    m_loadedPreset.clear();
    commit(!m_editing);
}

void ExcModel::resetBandThresh(int band)
{
    switch (band) {
    case 0: if (m_p.lo_thresh == HX_THRESH_INHERIT) return; break;
    case 1: if (m_p.mid_thresh == HX_THRESH_INHERIT) return; break;
    case 2: if (m_p.hi_thresh == HX_THRESH_INHERIT) return; break;
    default: return;
    }
    snap();
    if (band == 0) m_p.lo_thresh = HX_THRESH_INHERIT;
    else if (band == 1) m_p.mid_thresh = HX_THRESH_INHERIT;
    else m_p.hi_thresh = HX_THRESH_INHERIT;
    m_loadedPreset.clear();
    commit(!m_editing);
}

void ExcModel::loadPreset(const QString &name)
{
    char path[600];
    HxPreset p;
    char err[256] = "";
    if (hx_preset_path(name.toLocal8Bit().constData(), path, sizeof(path)) != 0) {
        setStatus(QStringLiteral("preset '%1' not found").arg(name));
        return;
    }
    if (hx_preset_parse_file(path, &p, err, sizeof(err)) != 0) {
        setStatus(QString::fromLocal8Bit(err));
        return;
    }
    snap();
    m_p = p;
    m_loadedPreset = name;
    commit(true);
    setStatus(QStringLiteral("loaded preset '%1'").arg(name));
}

void ExcModel::savePreset(const QString &name)
{
    QString clean = name.trimmed();
    if (clean.isEmpty()) return;
    clean.replace(QLatin1Char('/'), QLatin1Char('_'));
    const QString path = presetsDir(true) + QLatin1Char('/') + clean + QStringLiteral(".exc");
    if (hx_preset_save_file(path.toLocal8Bit().constData(), &m_p) == 0) {
        m_loadedPreset = clean;
        emit paramsChanged();
        emit presetsChanged();
        setStatus(QStringLiteral("saved %1").arg(path));
    } else {
        setStatus(QStringLiteral("could not write %1").arg(path));
    }
}

void ExcModel::reloadPresets() { emit presetsChanged(); }

void ExcModel::play()
{
    if (m_playing) return;
    if (m_chainOn) {
        setStatus(QStringLiteral("chain is on: audio already runs through huruexciter.sink — turn the chain off to use the standalone preview"));
        return;
    }
    m_engine->stopEngine();
    m_engine->setSourceFile(m_source);
    m_engine->resetStop();
    m_engineFailed = false;
    m_playing = true;
    m_engine->start();
    emit playingChanged();
    setStatus(m_source.isEmpty() ? QStringLiteral("playing test noise")
                                 : QStringLiteral("playing %1").arg(sourceLabel()));
}

void ExcModel::stop()
{
    if (!m_playing) return;
    m_engine->stopEngine();
    m_playing = false;
    emit playingChanged();
    setStatus(QStringLiteral("stopped"));
}

void ExcModel::togglePlay()
{
    if (m_playing) stop();
    else play();
}

void ExcModel::setSourceFile(const QString &pathIn)
{
    QString path = pathIn;
    if (path.startsWith(QStringLiteral("file://")))
        path = QUrl(path).toLocalFile();
    if (path == m_source) return;
    m_source = path;
    emit sourceChanged();
    if (m_playing) {
        stop();
        play();
    }
}

void ExcModel::demoSeed()
{
    HxPreset p;
    char err[128];
    char path[600];
    hx_preset_default(&p);
    if (hx_preset_path("vintage", path, sizeof(path)) == 0 &&
        hx_preset_parse_file(path, &p, err, sizeof(err)) == 0) {
        m_p = p;
        m_loadedPreset = QStringLiteral("vintage");
    }
    hx_preset_clamp(&m_p);
    m_undo.clear();
    m_redo.clear();
    m_demo = true;
    if (m_devProc) {
        m_devProc->disconnect(this);
        m_devProc->kill();
        m_devProc->deleteLater();
        m_devProc = nullptr;
    }
    // synthetic display levels for --shot: meters show life without an audio device
    const float inL = -26.4f, inR = -27.1f;
    const float outL = -25.2f, outR = -26.0f;
    const float axL = -38.5f, axR = -39.6f;
    m_level_db[HX_METER_IN][0] = inL;  m_level_db[HX_METER_IN][1] = inR;
    m_level_db[HX_METER_OUT][0] = outL; m_level_db[HX_METER_OUT][1] = outR;
    m_level_db[HX_METER_AX][0] = axL;  m_level_db[HX_METER_AX][1] = axR;
    m_peak_db[HX_METER_IN][0] = inL + 5.0f;   m_peak_db[HX_METER_IN][1] = inR + 5.2f;
    m_peak_db[HX_METER_OUT][0] = outL + 6.0f; m_peak_db[HX_METER_OUT][1] = outR + 6.2f;
    m_peak_db[HX_METER_AX][0] = axL + 6.0f;   m_peak_db[HX_METER_AX][1] = axR + 6.0f;
    m_running = true;
    writeShared();
    emit paramsChanged();
    emit levelsChanged();
    seedDemoDevices();
}

void ExcModel::refreshChain()
{
    if (m_demo) return;
    if (m_ctlProc || m_chainBusy) {
        /* A probe/action is already running: don't drop this refresh on
         * the floor (a toggle in between would use the stale racked flag
         * and call the wrong ctl). The running probe's finish handler
         * re-enters refreshChain(), so a single deferred retry suffices. */
        if (!m_chainRetryPending) {
            m_chainRetryPending = true;
            QTimer::singleShot(250, this, [this]() {
                m_chainRetryPending = false;
                refreshChain();
            });
        }
        return;
    }
    m_chainStage = 1;
    QProcess *probe = new QProcess(this);
    m_ctlProc = probe;
    connect(probe, &QProcess::errorOccurred, this, [this, probe](QProcess::ProcessError) {
        if (m_ctlProc != probe) { probe->deleteLater(); return; }
        m_ctlProc = nullptr;
        const bool was = m_racked;
        m_racked = false;
        m_rackSlot = -1;
        m_chainStage = 0;
        probe->deleteLater();
        if (was) emit chainChanged();
        refreshChainStatus();
    });
    connect(probe, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
            this, [this, probe](int rc, QProcess::ExitStatus status) {
        if (m_ctlProc != probe) { probe->deleteLater(); return; }
        m_ctlProc = nullptr;
        bool racked = false;
        int slot = -1;
        if (status == QProcess::NormalExit && rc == 0) {
            bool ok = false;
            const int v = QString::fromLocal8Bit(probe->readAllStandardOutput()).trimmed().toInt(&ok);
            if (ok && v >= 0) { racked = true; slot = v; }
        }
        probe->deleteLater();
        if (racked != m_racked || slot != m_rackSlot) {
            m_racked = racked;
            m_rackSlot = slot;
            emit chainChanged();
        }
        m_chainStage = 0;
        refreshChainStatus();
    });
    probe->start(QStringLiteral("hururack"),
                 QStringList{QStringLiteral("--slot-of"), QStringLiteral("huruexciter_ax")});
}

void ExcModel::refreshChainStatus()
{
    if (m_demo) return;
    if (m_ctlProc || m_chainBusy) {
        if (!m_chainStatusRetryPending) {
            m_chainStatusRetryPending = true;
            QTimer::singleShot(250, this, [this]() {
                m_chainStatusRetryPending = false;
                refreshChainStatus();
            });
        }
        return;
    }
    QProcess *p = new QProcess(this);
    m_ctlProc = p;
    connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError) {
        if (m_ctlProc == p) {
            m_ctlProc = nullptr;
            if (m_chainOn) { m_chainOn = false; emit chainChanged(); }
        }
        p->deleteLater();
    });
    connect(p, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
            this, [this, p](int, QProcess::ExitStatus) {
        bool on = false;
        bool byp = false;
        QString inp;
        QString tgt;
        const QString out = QString::fromLocal8Bit(p->readAllStandardOutput());
        for (const QString &line : out.split(QLatin1Char('\n'))) {
            if (line.startsWith(QLatin1String("conf:")) &&
                !line.contains(QLatin1String("(none)")))
                on = true;
            if (line.startsWith(QLatin1String("bypassed:")))
                byp = line.contains(QLatin1String("yes"));
            if (line.startsWith(QLatin1String("input:")))
                inp = line.mid(6).trimmed();
            if (line.startsWith(QLatin1String("target:")))
                tgt = line.mid(7).trimmed();
        }
        if (m_ctlProc != p) { p->deleteLater(); return; }
        m_ctlProc = nullptr;
        if (m_chainOn != on) { m_chainOn = on; emit chainChanged(); }
        if (m_chainBypassed != byp) { m_chainBypassed = byp; emit chainChanged(); }
        bool devChanged = false;
        if (!inp.isEmpty() && inp != QStringLiteral("(unset)") && m_inputRaw != inp) { m_inputRaw = inp; devChanged = true; }
        if (!tgt.isEmpty() && tgt != QStringLiteral("(unset)") && m_outputRaw != tgt) { m_outputRaw = tgt; devChanged = true; }
        if (devChanged) emit devicesChanged();
        p->deleteLater();
    });
    p->start(m_racked ? QStringLiteral("hururack-ctl") : QStringLiteral("huruexciter-ctl"),
             QStringList{QStringLiteral("status")});
}

void ExcModel::toggleChain()
{
    if (m_chainBusy) return;
    m_chainBusy = true;
    emit chainChanged();
    QProcess *p = new QProcess(this);
    m_ctlProc = p;
    const QString prog = m_racked ? QStringLiteral("hururack-ctl") : QStringLiteral("huruexciter-ctl");
    const QString action = m_chainOn ? QStringLiteral("off") : QStringLiteral("on");
    if (action == QLatin1String("on") && m_playing) stop();
    setStatus(action == QLatin1String("on")
                  ? QStringLiteral("enabling the huruexciter chain — PipeWire restarts, audio drops ~2 s…")
                  : QStringLiteral("disabling the huruexciter chain — PipeWire restarts, audio drops ~2 s…"));
    connect(p, &QProcess::errorOccurred, this, [this, p, prog](QProcess::ProcessError) {
        if (m_ctlProc == p) {
            m_ctlProc = nullptr;
            m_chainBusy = false;
            emit chainChanged();
            setStatus(QStringLiteral("%1 is not available (install it with 'make install')").arg(prog));
        }
        p->deleteLater();
    });
    connect(p, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
            this, [this, p, action, prog](int rc, QProcess::ExitStatus) {
        QString out = QString::fromLocal8Bit(p->readAllStandardOutput());
        const QString err = QString::fromLocal8Bit(p->readAllStandardError()).trimmed();
        const QStringList lines = out.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        const QString last = lines.isEmpty() ? QString() : lines.last().trimmed();
        if (m_ctlProc != p) { p->deleteLater(); return; }
        m_ctlProc = nullptr;
        m_chainBusy = false;
        /* Only a successful command changes the chain state: a failed "off"
         * must not report the chain as disabled. */
        if (rc == 0) m_chainOn = (action == QLatin1String("on"));
        emit chainChanged();
        if (rc != 0)
            setStatus(err.isEmpty() ? QStringLiteral("%1 %2 failed (rc %3)").arg(prog, action).arg(rc)
                                    : err);
        else
            setStatus(last.isEmpty() ? QStringLiteral("chain %1").arg(action) : last);
        p->deleteLater();
        QTimer::singleShot(1200, this, &ExcModel::refreshChain);
    });
    p->start(prog, QStringList{action});
}

void ExcModel::runCtlAction(const QString &action, const QStringList &args, const QString &busyText)
{
    if (m_chainBusy) return;
    const QString prog = m_racked ? QStringLiteral("hururack-ctl") : QStringLiteral("huruexciter-ctl");
    m_chainBusy = true;
    emit chainChanged();
    setStatus(busyText);
    QProcess *p = new QProcess(this);
    m_ctlProc = p;
    connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError) {
        if (m_ctlProc == p) {
            m_ctlProc = nullptr;
            m_chainBusy = false;
            emit chainChanged();
            setStatus(QStringLiteral("%1 is not available (install it with 'make install')").arg(p->program()));
        }
        p->deleteLater();
    });
    connect(p, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
            this, [this, p, action](int rc, QProcess::ExitStatus) {
        const QString out = QString::fromLocal8Bit(p->readAllStandardOutput());
        const QString err = QString::fromLocal8Bit(p->readAllStandardError()).trimmed();
        const QStringList lines = out.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        const QString last = lines.isEmpty() ? QString() : lines.last().trimmed();
        if (m_ctlProc != p) { p->deleteLater(); return; }
        m_ctlProc = nullptr;
        m_chainBusy = false;
        if (rc == 0 && action == QLatin1String("bypass")) m_chainBypassed = true;
        else if (rc == 0 && action == QLatin1String("use")) m_chainBypassed = false;
        emit chainChanged();
        if (rc != 0)
            setStatus(err.isEmpty() ? QStringLiteral("%1 %2 failed (rc %3)").arg(p->program(), action).arg(rc)
                                    : err);
        else
            setStatus(last.isEmpty() ? QStringLiteral("chain %1").arg(action) : last);
        p->deleteLater();
        QTimer::singleShot(1200, this, &ExcModel::refreshChain);
    });
    p->start(prog, QStringList{action} + args);
}

void ExcModel::toggleChainBypass()
{
    if (m_chainBusy || !m_chainOn) return;
    if (m_chainBypassed)
        runCtlAction(QStringLiteral("use"), {},
                     QStringLiteral("routing audio back through the chain…"));
    else
        runCtlAction(QStringLiteral("bypass"), {},
                     QStringLiteral("bypassing the chain — audio goes straight to hardware, no restart…"));
}

void ExcModel::setInputIndex(int index)
{
    if (m_chainBusy) return;
    if (index < 0 || index >= m_inputRaws.size()) return;
    const QString raw = m_inputRaws.value(index);
    if (raw == m_inputRaw) return;
    m_inputRaw = raw;
    emit devicesChanged();
    runCtlAction(QStringLiteral("input"), QStringList{raw},
                 QStringLiteral("switching chain input — PipeWire restarts, audio drops ~2 s…"));
}

void ExcModel::setOutputIndex(int index)
{
    if (m_chainBusy) return;
    if (index < 0 || index >= m_outputRaws.size()) return;
    const QString raw = m_outputRaws.value(index);
    if (raw == m_outputRaw) return;
    m_outputRaw = raw;
    emit devicesChanged();
    runCtlAction(QStringLiteral("output"), QStringList{raw},
                 QStringLiteral("switching chain output — PipeWire restarts, audio drops ~2 s…"));
}

void ExcModel::refreshDevices()
{
    if (m_devProc) return;
    if (m_demo) {
        seedDemoDevices();
        return;
    }
    startDeviceFetch(true);
}

void ExcModel::startDeviceFetch(bool sources)
{
    const QString prog = QStringLiteral("huruexciter-ctl");
    QProcess *p = new QProcess(this);
    m_devProc = p;
    connect(p, &QProcess::errorOccurred, this, [this, p, sources](QProcess::ProcessError) {
        if (m_devProc == p) m_devProc = nullptr;
        p->deleteLater();
        if (sources) {
            startDeviceFetch(false);
        } else {
            setStatus(QStringLiteral("no device list — huruexciter-ctl sources/sinks failed"));
        }
    });
    connect(p, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
            this, [this, p, sources](int rc, QProcess::ExitStatus) {
        if (m_devProc != p) { p->deleteLater(); return; }
        m_devProc = nullptr;
        if (rc == 0)
            parseDevices(sources, QString::fromLocal8Bit(p->readAllStandardOutput()));
        p->deleteLater();
        if (sources) startDeviceFetch(false);
    });
    p->start(prog, QStringList{sources ? QStringLiteral("sources") : QStringLiteral("sinks")});
}

void ExcModel::parseDevices(bool sources, const QString &out)
{
    QStringList raws;
    QStringList labels;
    if (sources) {
        raws << QStringLiteral("system");
        labels << QStringLiteral("System audio (huruexciter.sink)");
    }
    const QStringList lines = out.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QStringList parts = line.split(QLatin1Char('\t'));
        if (parts.isEmpty()) continue;
        const QString name = parts.value(0).trimmed();
        if (name.isEmpty()) continue;
        const QString desc = parts.value(1).trimmed();
        raws << name;
        labels << (desc.isEmpty() ? name : desc);
    }
    if (sources) {
        if (!m_inputRaw.isEmpty() && !raws.contains(m_inputRaw)) {
            raws << m_inputRaw;
            labels << m_inputRaw + QStringLiteral(" (not present)");
        }
        m_inputRaws = raws;
        m_inputLabels = labels;
    } else {
        if (!m_outputRaw.isEmpty() && !raws.contains(m_outputRaw)) {
            raws << m_outputRaw;
            labels << m_outputRaw + QStringLiteral(" (not present)");
        }
        m_outputRaws = raws;
        m_outputLabels = labels;
    }
    emit devicesChanged();
}

void ExcModel::seedDemoDevices()
{
    m_inputRaws = { QStringLiteral("system"),
                    QStringLiteral("alsa_input.pci-0000_00_1f.3.analog-stereo"),
                    QStringLiteral("alsa_output.pci-0000_00_1f.3.analog-stereo.monitor") };
    m_inputLabels = { QStringLiteral("system (system audio)"),
                      QStringLiteral("Built-in Microphone"),
                      QStringLiteral("Monitor of Built-in Speakers") };
    m_outputRaws = { QStringLiteral("alsa_output.pci-0000_00_1f.3.analog-stereo") };
    m_outputLabels = { QStringLiteral("Built-in Speakers") };
    m_inputRaw = QStringLiteral("system");
    m_outputRaw = m_outputRaws.value(0);
    emit devicesChanged();
}

void ExcModel::poll()
{
    if (!m_sh || m_demo) return;
    const auto clearMeters = [this]() {
        m_running = false;
        for (int m = 0; m < HX_METER_COUNT; ++m)
            for (int c = 0; c < HX_MAX_CH; ++c) {
                m_level_db[m][c] = -120.0f;
                m_peak_db[m][c] = -120.0f;
            }
        emit levelsChanged();
    };
    unsigned p1 = __atomic_load_n(&m_sh->pseq, __ATOMIC_ACQUIRE);
    if (p1 == m_lastPseq) {
        m_stuckOdd = 0;
        /* No fresh levels, but a publisher that stopped without a final
         * pseq bump (or died) must not leave the meters/running flag stuck
         * live: re-check the plain running flag before giving up. */
        if (m_running && !m_sh->running) {
            clearMeters();
        }
        return;
    }
    if (p1 & 1u) {
        /* A publisher killed inside its odd sequence window leaves pseq odd
         * forever, so the p1==m_lastPseq branch above never runs. During a
         * live publication running stays 1, so a cleared running flag here is
         * already a stop; otherwise the same odd value seen on two polls in a
         * row means the publisher is gone. */
        if (m_running && !m_sh->running) {
            m_stuckOdd = 0;
            clearMeters();
            return;
        }
        if (p1 != m_stuckOdd) { m_stuckOdd = p1; return; }
        m_stuckOdd = 0;
        if (m_running) clearMeters();
        return;
    }
    m_stuckOdd = 0;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    const int running = m_sh->running;
    const unsigned long long frames = m_sh->frames;
    float lv[HX_METER_COUNT][HX_MAX_CH];
    float pv[HX_METER_COUNT][HX_MAX_CH];
    for (int c = 0; c < HX_MAX_CH; ++c) {
        lv[HX_METER_IN][c] = m_sh->in_level_db[c];
        lv[HX_METER_OUT][c] = m_sh->out_level_db[c];
        lv[HX_METER_AX][c] = m_sh->ax_level_db[c];
        pv[HX_METER_IN][c] = m_sh->in_peak_db[c];
        pv[HX_METER_OUT][c] = m_sh->out_peak_db[c];
        pv[HX_METER_AX][c] = m_sh->ax_peak_db[c];
    }
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    unsigned p2 = __atomic_load_n(&m_sh->pseq, __ATOMIC_ACQUIRE);
    if (p1 != p2) return;
    m_lastPseq = p1;

    const bool changedRunning = (m_running != (running != 0));
    m_running = running != 0;
    m_lastFrames = frames;
    if (!m_running) {
        for (int m = 0; m < HX_METER_COUNT; ++m)
            for (int c = 0; c < HX_MAX_CH; ++c) {
                if (m_level_db[m][c] > -119.0f || m_peak_db[m][c] > -119.0f) {
                    m_level_db[m][c] = -120.0f;
                    m_peak_db[m][c] = -120.0f;
                }
            }
        emit levelsChanged();
        (void)changedRunning;
        return;
    }
    for (int m = 0; m < HX_METER_COUNT; ++m)
        for (int c = 0; c < HX_MAX_CH; ++c) {
            auto fix = [](float v) {
                if (!std::isfinite(v)) return -120.0f;
                if (v < -120.0f) return -120.0f;
                if (v > 24.0f) return 24.0f;
                return v;
            };
            m_level_db[m][c] = fix(lv[m][c]);
            m_peak_db[m][c] = fix(pv[m][c]);
        }
    emit levelsChanged();
}
