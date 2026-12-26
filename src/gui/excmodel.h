#pragma once

#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>
#include <QVector>

#include <vector>

#include "huruexciter_dsp.h"
#include "huruexciter_shared.h"

class ExcEngine;
class QProcess;

// The window's model: the HxPreset (mode, meter, gains, AX MIX, analog
// noise/mains), undo/redo, presets as .exc files, the shared-mmap handoff to
// the audio thread/plugin, meters, and the PipeWire chain controls.
class ExcModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int mode READ mode NOTIFY paramsChanged)
    Q_PROPERTY(QString modeName READ modeName NOTIFY paramsChanged)
    Q_PROPERTY(int meterMode READ meterMode NOTIFY paramsChanged)
    Q_PROPERTY(QString meterName READ meterName NOTIFY paramsChanged)
    Q_PROPERTY(double inputDb READ inputDb NOTIFY paramsChanged)
    Q_PROPERTY(double axMix READ axMix NOTIFY paramsChanged)
    Q_PROPERTY(double outputDb READ outputDb NOTIFY paramsChanged)
    Q_PROPERTY(double noise READ noise NOTIFY paramsChanged)
    Q_PROPERTY(int mainsHz READ mainsHz NOTIFY paramsChanged)
    // model tuning exposed by the window's MODEL panel (band topology and
    // per-band overrides; -1000 / 1000 sentinels are never surfaced: the
    // *Inherit booleans say whether a band follows the shared drive/thresh)
    Q_PROPERTY(int bands READ bands NOTIFY paramsChanged)
    Q_PROPERTY(double splitHz READ splitHz NOTIFY paramsChanged)
    Q_PROPERTY(double split2Hz READ split2Hz NOTIFY paramsChanged)
    Q_PROPERTY(double midMix READ midMix NOTIFY paramsChanged)
    Q_PROPERTY(double hiMix READ hiMix NOTIFY paramsChanged)
    Q_PROPERTY(int stereo READ stereo NOTIFY paramsChanged)
    Q_PROPERTY(int linearPhase READ linearPhase NOTIFY paramsChanged)
    Q_PROPERTY(double driveDb READ driveDb NOTIFY paramsChanged)
    Q_PROPERTY(double threshDb READ threshDb NOTIFY paramsChanged)
    Q_PROPERTY(double loDrive READ loDrive NOTIFY paramsChanged)
    Q_PROPERTY(bool loDriveInherit READ loDriveInherit NOTIFY paramsChanged)
    Q_PROPERTY(double hiDrive READ hiDrive NOTIFY paramsChanged)
    Q_PROPERTY(bool hiDriveInherit READ hiDriveInherit NOTIFY paramsChanged)
    Q_PROPERTY(double midDrive READ midDrive NOTIFY paramsChanged)
    Q_PROPERTY(bool midDriveInherit READ midDriveInherit NOTIFY paramsChanged)
    Q_PROPERTY(double loThresh READ loThresh NOTIFY paramsChanged)
    Q_PROPERTY(bool loThreshInherit READ loThreshInherit NOTIFY paramsChanged)
    Q_PROPERTY(double hiThresh READ hiThresh NOTIFY paramsChanged)
    Q_PROPERTY(bool hiThreshInherit READ hiThreshInherit NOTIFY paramsChanged)
    Q_PROPERTY(double midThresh READ midThresh NOTIFY paramsChanged)
    Q_PROPERTY(bool midThreshInherit READ midThreshInherit NOTIFY paramsChanged)
    Q_PROPERTY(QStringList presets READ presets NOTIFY presetsChanged)
    Q_PROPERTY(QString loadedPreset READ loadedPreset NOTIFY paramsChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY historyChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY historyChanged)
    Q_PROPERTY(bool playing READ playing NOTIFY playingChanged)
    Q_PROPERTY(bool engineRunning READ engineRunning NOTIFY levelsChanged)
    Q_PROPERTY(QString sourceLabel READ sourceLabel NOTIFY sourceChanged)
    Q_PROPERTY(QString sourceFile READ sourceFile NOTIFY sourceChanged)
    Q_PROPERTY(double meterL READ meterL NOTIFY levelsChanged)
    Q_PROPERTY(double meterR READ meterR NOTIFY levelsChanged)
    Q_PROPERTY(double meterPeakL READ meterPeakL NOTIFY levelsChanged)
    Q_PROPERTY(double meterPeakR READ meterPeakR NOTIFY levelsChanged)
    Q_PROPERTY(double levelInL READ levelInL NOTIFY levelsChanged)
    Q_PROPERTY(double levelInR READ levelInR NOTIFY levelsChanged)
    Q_PROPERTY(double levelOutL READ levelOutL NOTIFY levelsChanged)
    Q_PROPERTY(double levelOutR READ levelOutR NOTIFY levelsChanged)
    Q_PROPERTY(double levelAxL READ levelAxL NOTIFY levelsChanged)
    Q_PROPERTY(double levelAxR READ levelAxR NOTIFY levelsChanged)
    Q_PROPERTY(QString sharedPath READ sharedPath CONSTANT)
    Q_PROPERTY(QString status READ status WRITE setStatus NOTIFY statusChanged)
    Q_PROPERTY(bool chainOn READ chainOn NOTIFY chainChanged)
    Q_PROPERTY(bool chainBusy READ chainBusy NOTIFY chainChanged)
    Q_PROPERTY(bool chainBypassed READ chainBypassed NOTIFY chainChanged)
    Q_PROPERTY(bool racked READ racked NOTIFY chainChanged)
    Q_PROPERTY(int rackSlot READ rackSlot NOTIFY chainChanged)
    Q_PROPERTY(QStringList inputLabels READ inputLabels NOTIFY devicesChanged)
    Q_PROPERTY(QStringList outputLabels READ outputLabels NOTIFY devicesChanged)
    Q_PROPERTY(QString input READ input NOTIFY devicesChanged)
    Q_PROPERTY(QString output READ output NOTIFY devicesChanged)
    Q_PROPERTY(QString inputRaw READ inputRaw NOTIFY devicesChanged)
    Q_PROPERTY(int inputIndex READ inputIndex NOTIFY devicesChanged)
    Q_PROPERTY(int outputIndex READ outputIndex NOTIFY devicesChanged)

public:
    explicit ExcModel(QObject *parent = nullptr);
    ~ExcModel() override;

    int mode() const { return m_p.mode; }
    QString modeName() const { return QString::fromLatin1(hx_mode_name(m_p.mode)); }
    int meterMode() const { return m_p.meter; }
    QString meterName() const { return QString::fromLatin1(hx_meter_name(m_p.meter)); }
    double inputDb() const { return m_p.input_db; }
    double axMix() const { return m_p.ax_mix; }
    double outputDb() const { return m_p.output_db; }
    double noise() const { return m_p.noise; }
    int mainsHz() const { return m_p.mains_hz; }
    int bands() const { return m_p.bands; }
    double splitHz() const { return m_p.split_hz; }
    double split2Hz() const { return m_p.split2_hz; }
    double midMix() const { return m_p.mid_mix; }
    double hiMix() const { return m_p.hi_mix; }
    int stereo() const { return m_p.stereo; }
    int linearPhase() const { return m_p.linear_phase; }
    double driveDb() const { return m_p.drive_db; }
    double threshDb() const { return m_p.thresh_db; }
    double loDrive() const { return m_p.lo_drive == HX_DRIVE_INHERIT ? m_p.drive_db : m_p.lo_drive; }
    bool loDriveInherit() const { return m_p.lo_drive == HX_DRIVE_INHERIT; }
    double hiDrive() const { return m_p.hi_drive == HX_DRIVE_INHERIT ? m_p.drive_db : m_p.hi_drive; }
    bool hiDriveInherit() const { return m_p.hi_drive == HX_DRIVE_INHERIT; }
    double midDrive() const { return m_p.mid_drive == HX_DRIVE_INHERIT ? m_p.drive_db : m_p.mid_drive; }
    bool midDriveInherit() const { return m_p.mid_drive == HX_DRIVE_INHERIT; }
    double loThresh() const { return m_p.lo_thresh == HX_THRESH_INHERIT ? m_p.thresh_db : m_p.lo_thresh; }
    bool loThreshInherit() const { return m_p.lo_thresh == HX_THRESH_INHERIT; }
    double hiThresh() const { return m_p.hi_thresh == HX_THRESH_INHERIT ? m_p.thresh_db : m_p.hi_thresh; }
    bool hiThreshInherit() const { return m_p.hi_thresh == HX_THRESH_INHERIT; }
    double midThresh() const { return m_p.mid_thresh == HX_THRESH_INHERIT ? m_p.thresh_db : m_p.mid_thresh; }
    bool midThreshInherit() const { return m_p.mid_thresh == HX_THRESH_INHERIT; }
    QStringList presets() const;
    QString loadedPreset() const { return m_loadedPreset; }
    bool canUndo() const { return !m_undo.empty(); }
    bool canRedo() const { return !m_redo.empty(); }
    bool playing() const { return m_playing; }
    bool engineRunning() const { return m_running; }
    bool chainOn() const { return m_chainOn; }
    bool chainBusy() const { return m_chainBusy; }
    bool chainBypassed() const { return m_chainBypassed; }
    bool racked() const { return m_racked; }
    int rackSlot() const { return m_rackSlot; }
    QStringList inputLabels() const { return m_inputLabels; }
    QStringList outputLabels() const { return m_outputLabels; }
    QString input() const
    {
        const int i = m_inputRaws.indexOf(m_inputRaw);
        if (i >= 0) return m_inputLabels.value(i);
        return m_inputRaw.isEmpty() ? QStringLiteral("(unset)") : m_inputRaw;
    }
    QString output() const
    {
        const int i = m_outputRaws.indexOf(m_outputRaw);
        if (i >= 0) return m_outputLabels.value(i);
        return m_outputRaw.isEmpty() ? QStringLiteral("(unset)") : m_outputRaw;
    }
    QString inputRaw() const { return m_inputRaw; }
    int inputIndex() const { return m_inputRaws.indexOf(m_inputRaw); }
    int outputIndex() const { return m_outputRaws.indexOf(m_outputRaw); }
    QString sourceLabel() const;
    QString sourceFile() const { return m_source; }
    double meterL() const { return selectedLevel(m_p.meter, 0); }
    double meterR() const { return selectedLevel(m_p.meter, 1); }
    double meterPeakL() const { return selectedPeak(m_p.meter, 0); }
    double meterPeakR() const { return selectedPeak(m_p.meter, 1); }
    double levelInL() const { return m_level_db[0][0]; }
    double levelInR() const { return m_level_db[0][1]; }
    double levelOutL() const { return m_level_db[1][0]; }
    double levelOutR() const { return m_level_db[1][1]; }
    double levelAxL() const { return m_level_db[2][0]; }
    double levelAxR() const { return m_level_db[2][1]; }
    QString sharedPath() const { return m_sharedPath; }
    QString status() const { return m_status; }
    void setStatus(const QString &s);

    HxPreset rawPreset() const { return m_p; }
    void setRawPreset(const HxPreset &p, const QString &name = QString());
    HxShared *shared() const { return m_sh; }

    Q_INVOKABLE void setMode(int mode);
    Q_INVOKABLE void setMeterMode(int meter);
    Q_INVOKABLE void setInputDb(double db);
    Q_INVOKABLE void setAxMix(double mix);
    Q_INVOKABLE void setOutputDb(double db);
    Q_INVOKABLE void setNoise(double noise);
    Q_INVOKABLE void setMainsHz(int hz);
    Q_INVOKABLE void setBands(int bands);
    Q_INVOKABLE void setSplitHz(double hz);
    Q_INVOKABLE void setSplit2Hz(double hz);
    Q_INVOKABLE void setMidMix(double mix);
    Q_INVOKABLE void setHiMix(double mix);
    Q_INVOKABLE void setStereo(int stereo);
    Q_INVOKABLE void setLinearPhase(int on);
    Q_INVOKABLE void setDriveDb(double db);
    Q_INVOKABLE void setThreshDb(double db);
    Q_INVOKABLE void setLoDrive(double db);
    Q_INVOKABLE void setHiDrive(double db);
    Q_INVOKABLE void setMidDrive(double db);
    Q_INVOKABLE void setLoThresh(double db);
    Q_INVOKABLE void setHiThresh(double db);
    Q_INVOKABLE void setMidThresh(double db);
    /* band: 0 = low, 1 = mid, 2 = high; back to following the shared value */
    Q_INVOKABLE void resetBandDrive(int band);
    Q_INVOKABLE void resetBandThresh(int band);
    Q_INVOKABLE void beginEdit();
    Q_INVOKABLE void endEdit();
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    Q_INVOKABLE void loadPreset(const QString &name);
    Q_INVOKABLE void savePreset(const QString &name);
    Q_INVOKABLE void reloadPresets();
    Q_INVOKABLE void play();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void togglePlay();
    Q_INVOKABLE void toggleChain();
    Q_INVOKABLE void toggleChainBypass();
    Q_INVOKABLE void setInputIndex(int index);
    Q_INVOKABLE void setOutputIndex(int index);
    Q_INVOKABLE void refreshDevices();
    Q_INVOKABLE void setSourceFile(const QString &path);
    Q_INVOKABLE void demoSeed();
    Q_INVOKABLE double binFreq(int b) const { return hx_bin_freq(b); }

signals:
    void paramsChanged();
    void presetsChanged();
    void historyChanged();
    void playingChanged();
    void sourceChanged();
    void levelsChanged();
    void statusChanged();
    void chainChanged();
    void devicesChanged();

private slots:
    void poll();
    void refreshChain();
    void refreshChainStatus();
    void runCtlAction(const QString &action, const QStringList &args, const QString &busyText);
    void startDeviceFetch(bool sources);
    void parseDevices(bool sources, const QString &out);

private:
    double selectedLevel(int meter, int ch) const;
    double selectedPeak(int meter, int ch) const;
    void commit(bool history = true);
    void writeShared();
    void snap();
    QString presetsDir(bool create) const;
    void seedDemoDevices();

    HxPreset m_p;
    QString m_loadedPreset;
    std::vector<HxPreset> m_undo, m_redo;
    bool m_editing = false;
    HxPreset m_editBase;

    HxShared *m_sh = nullptr;
    QString m_sharedPath;
    QTimer m_poll;
    bool m_running = false;
    unsigned m_lastPseq = 0;
    unsigned m_stuckOdd = 0;
    unsigned long long m_lastFrames = 0;
    float m_level_db[HX_METER_COUNT][HX_MAX_CH];
    float m_peak_db[HX_METER_COUNT][HX_MAX_CH];

    ExcEngine *m_engine = nullptr;
    bool m_playing = false;
    bool m_engineFailed = false;
    QString m_source;
    QString m_status;
    bool m_demo = false;

    QProcess *m_ctlProc = nullptr;
    QTimer m_chainPoll;
    bool m_chainOn = false;
    bool m_chainBusy = false;
    bool m_chainRetryPending = false;
    bool m_chainStatusRetryPending = false;
    bool m_chainBypassed = false;
    bool m_racked = false;
    int m_rackSlot = -1;
    int m_chainStage = 0;
    QStringList m_inputRaws{QStringLiteral("system")};
    QStringList m_inputLabels{QStringLiteral("System audio (huruexciter.sink)")};
    QStringList m_outputRaws;
    QStringList m_outputLabels;
    QString m_inputRaw = QStringLiteral("system");
    QString m_outputRaw;
    QProcess *m_devProc = nullptr;
};
