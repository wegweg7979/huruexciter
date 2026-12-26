// Model tests: exciter parameters, undo/redo, presets, shared-file handoff,
// meters, and the audio engine running against a null output
// (HURUEXCITER_PLAYER=null).
#include <QtTest>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>

#include <cmath>

#include "excmodel.h"
#include "huruexciter_shared.h"
#include "theme.h"

class GuiTests : public QObject
{
    Q_OBJECT
private slots:
    void init();
    void cleanup();

    void defaultsAndClamping();
    void undoRedo();
    void editGrouping();
    void presetRoundTrip();
    void sharedRoundTrip();
    void modelTuningControls();
    void engineTestSource();
    void playerArgsReadStdin();
    void playerExitReportsFailure();
    void decoderStallReportsFailure();
    void engineFileSource();
    void engineShortReads();
    void invalidSourceStopsPlayback();
    void statusCommandIsReadOnly();
    void themeWatcherReloads();
    void pollStaleRunning();
    void chainToggleDryRun();
    void rackedLocksRouting();

private:
    QTemporaryDir *m_tmp = nullptr;
};

void GuiTests::init()
{
    m_tmp = new QTemporaryDir;
    qputenv("XDG_CONFIG_HOME", (m_tmp->path() + "/config").toUtf8());
    qputenv("XDG_RUNTIME_DIR", m_tmp->path().toUtf8());
    qunsetenv("HURUEXCITER_SHARED");
    qputenv("HURUEXCITER_PLAYER", "null");
}

void GuiTests::cleanup()
{
    qunsetenv("HURUEXCITER_PLAYER");
    delete m_tmp;
    m_tmp = nullptr;
}

static HxPreset factoryPreset()
{
    HxPreset p;
    hx_preset_default(&p);
    return p;
}

void GuiTests::defaultsAndClamping()
{
    ExcModel exc;
    exc.setRawPreset(factoryPreset());
    QCOMPARE(exc.mode(), (int)HX_MODE_MIX1);
    QCOMPARE(exc.modeName(), QStringLiteral("mix1"));
    QCOMPARE(exc.meterMode(), (int)HX_METER_OUT);
    QCOMPARE(exc.meterName(), QStringLiteral("out"));
    QVERIFY(qAbs(exc.inputDb()) < 1e-6);
    QVERIFY(qAbs(exc.axMix() - 7.87) < 1e-3);
    QVERIFY(qAbs(exc.outputDb() + 2.5) < 1e-3);
    QVERIFY(qAbs(exc.noise()) < 1e-6);
    QCOMPARE(exc.mainsHz(), 0);

    exc.setInputDb(99.0);
    QCOMPARE(exc.rawPreset().input_db, 18.0f);
    exc.setInputDb(-99.0);
    QCOMPARE(exc.rawPreset().input_db, -18.0f);
    exc.setAxMix(99.0);
    QCOMPARE(exc.rawPreset().ax_mix, 10.0f);
    exc.setAxMix(-5.0);
    QCOMPARE(exc.rawPreset().ax_mix, 0.0f);
    exc.setOutputDb(99.0);
    QCOMPARE(exc.rawPreset().output_db, 18.0f);
    exc.setOutputDb(-99.0);
    QCOMPARE(exc.rawPreset().output_db, -18.0f);
    exc.setNoise(99.0);
    QCOMPARE(exc.rawPreset().noise, 10.0f);
    exc.setNoise(-1.0);
    QCOMPARE(exc.rawPreset().noise, 0.0f);
    exc.setMode(3);
    QCOMPARE(exc.mode(), (int)HX_MODE_AX);
    exc.setMode(99);
    QCOMPARE(exc.mode(), (int)HX_MODE_AX);
    exc.setMeterMode(0);
    QCOMPARE(exc.meterMode(), (int)HX_METER_IN);
    exc.setMainsHz(50);
    QCOMPARE(exc.mainsHz(), 50);
    exc.setMainsHz(55);
    QCOMPARE(exc.mainsHz(), 50);
    exc.setMainsHz(60);
    QCOMPARE(exc.mainsHz(), 60);

    /* stereo is preset/CLI tuning (no face control): the model keeps it,
     * and the clamp sends anything but ms back to lr */
    QCOMPARE(exc.rawPreset().stereo, (int)HX_STEREO_LR);
    HxPreset badStereo = factoryPreset();
    badStereo.stereo = 99;
    exc.setRawPreset(badStereo);
    QCOMPARE(exc.rawPreset().stereo, (int)HX_STEREO_LR);

    /* two-band tuning (no face control): the model keeps bands/split/hi_mix,
     * defaults are bands=1 / 2500 Hz / 5.0, and the clamp sends invalid
     * values back to those bounds */
    QCOMPARE(exc.rawPreset().bands, 1);
    QVERIFY(qAbs(exc.rawPreset().split_hz - 2500.0f) < 1e-3);
    QVERIFY(qAbs(exc.rawPreset().hi_mix - 5.0f) < 1e-3);
    HxPreset badBands = factoryPreset();
    badBands.bands = 99;
    badBands.split_hz = 99999.0f;
    badBands.hi_mix = -1.0f;
    exc.setRawPreset(badBands);
    QCOMPARE(exc.rawPreset().bands, 1);
    QCOMPARE(exc.rawPreset().split_hz, 10000.0f);
    QCOMPARE(exc.rawPreset().hi_mix, 0.0f);
    badBands.bands = 2;
    badBands.split_hz = 100.0f;
    badBands.hi_mix = 99.0f;
    exc.setRawPreset(badBands);
    QCOMPARE(exc.rawPreset().bands, 2);
    QCOMPARE(exc.rawPreset().split_hz, 500.0f);
    QCOMPARE(exc.rawPreset().hi_mix, 10.0f);

    /* linear-phase is preset/CLI tuning (no face control): the model keeps
     * it, the default is off, and the clamp sends anything but 1 to off */
    QCOMPARE(exc.rawPreset().linear_phase, 0);
    HxPreset badLp = factoryPreset();
    badLp.linear_phase = 99;
    exc.setRawPreset(badLp);
    QCOMPARE(exc.rawPreset().linear_phase, 0);
    badLp.linear_phase = 1;
    exc.setRawPreset(badLp);
    QCOMPARE(exc.rawPreset().linear_phase, 1);

    /* per-band tuning (no face control): the model keeps the four
     * overrides, defaults are the inherit sentinels, and the clamp sends
     * ordinary out-of-range values to the drive/thresh bounds while the
     * sentinel itself survives */
    QCOMPARE(exc.rawPreset().lo_drive, HX_DRIVE_INHERIT);
    QCOMPARE(exc.rawPreset().hi_drive, HX_DRIVE_INHERIT);
    QCOMPARE(exc.rawPreset().lo_thresh, HX_THRESH_INHERIT);
    QCOMPARE(exc.rawPreset().hi_thresh, HX_THRESH_INHERIT);
    HxPreset badPb = factoryPreset();
    badPb.lo_drive = 99.0f;
    badPb.hi_drive = -5.0f;
    badPb.lo_thresh = 10.0f;
    badPb.hi_thresh = -90.0f;
    exc.setRawPreset(badPb);
    QCOMPARE(exc.rawPreset().lo_drive, 30.0f);
    QCOMPARE(exc.rawPreset().hi_drive, 0.0f);
    QCOMPARE(exc.rawPreset().lo_thresh, 0.0f);
    QCOMPARE(exc.rawPreset().hi_thresh, -60.0f);
    badPb.lo_drive = HX_DRIVE_INHERIT;
    badPb.lo_thresh = HX_THRESH_INHERIT;
    exc.setRawPreset(badPb);
    QCOMPARE(exc.rawPreset().lo_drive, HX_DRIVE_INHERIT);
    QCOMPARE(exc.rawPreset().lo_thresh, HX_THRESH_INHERIT);

    /* three-band tuning (no face control): the model keeps bands=3 /
     * split2 / mid_mix and the mid overrides, defaults are bands=1 /
     * 6000 Hz / 5.0 / inherit, invalid bands clamp to 1, split2 clamps
     * to 500..10000 and is raised above split (min(10000, 2*split)) */
    QCOMPARE(exc.rawPreset().split2_hz, 6000.0f);
    QCOMPARE(exc.rawPreset().mid_mix, 5.0f);
    QCOMPARE(exc.rawPreset().mid_drive, HX_DRIVE_INHERIT);
    QCOMPARE(exc.rawPreset().mid_thresh, HX_THRESH_INHERIT);
    HxPreset bad3 = factoryPreset();
    bad3.bands = 4;
    bad3.split_hz = 2500.0f;
    bad3.split2_hz = 99999.0f;
    bad3.mid_mix = 99.0f;
    bad3.mid_drive = 99.0f;
    bad3.mid_thresh = -90.0f;
    exc.setRawPreset(bad3);
    QCOMPARE(exc.rawPreset().bands, 1);
    QCOMPARE(exc.rawPreset().split2_hz, 10000.0f);
    QCOMPARE(exc.rawPreset().mid_mix, 10.0f);
    QCOMPARE(exc.rawPreset().mid_drive, 30.0f);
    QCOMPARE(exc.rawPreset().mid_thresh, -60.0f);
    bad3.bands = 3;
    bad3.split2_hz = 100.0f;
    bad3.mid_mix = -1.0f;
    bad3.mid_drive = -5.0f;
    bad3.mid_thresh = 10.0f;
    exc.setRawPreset(bad3);
    QCOMPARE(exc.rawPreset().bands, 3);
    QCOMPARE(exc.rawPreset().split2_hz, 5000.0f); /* 100 -> 500, then 2*split */
    QCOMPARE(exc.rawPreset().mid_mix, 0.0f);
    QCOMPARE(exc.rawPreset().mid_drive, 0.0f);
    QCOMPARE(exc.rawPreset().mid_thresh, 0.0f);
    bad3.mid_drive = HX_DRIVE_INHERIT;
    bad3.mid_thresh = HX_THRESH_INHERIT;
    exc.setRawPreset(bad3);
    QCOMPARE(exc.rawPreset().mid_drive, HX_DRIVE_INHERIT);
    QCOMPARE(exc.rawPreset().mid_thresh, HX_THRESH_INHERIT);
}

void GuiTests::undoRedo()
{
    ExcModel exc;
    exc.setRawPreset(factoryPreset());
    exc.setOutputDb(-6.0);
    QVERIFY(exc.canUndo());
    exc.setMode(HX_MODE_MIX2);
    exc.undo();
    QCOMPARE(exc.mode(), (int)HX_MODE_MIX1);
    QVERIFY(qAbs(exc.outputDb() + 6.0) < 1e-3);
    exc.undo();
    QVERIFY(qAbs(exc.outputDb() + 2.5) < 1e-3);
    QVERIFY(exc.canRedo());
    exc.redo();
    QVERIFY(qAbs(exc.outputDb() + 6.0) < 1e-3);
    exc.redo();
    QCOMPARE(exc.mode(), (int)HX_MODE_MIX2);
    QVERIFY(!exc.canRedo());
}

void GuiTests::editGrouping()
{
    ExcModel exc;
    exc.setRawPreset(factoryPreset());
    exc.beginEdit();
    exc.setInputDb(3.0);
    exc.setInputDb(4.5);
    exc.setAxMix(6.0);
    exc.endEdit();
    QVERIFY(qAbs(exc.inputDb() - 4.5) < 1e-3);
    QVERIFY(qAbs(exc.axMix() - 6.0) < 1e-3);
    exc.undo();
    QVERIFY(qAbs(exc.inputDb()) < 1e-3);
    QVERIFY(qAbs(exc.axMix() - 7.87) < 1e-3);
    QVERIFY(!exc.canUndo());
}

void GuiTests::presetRoundTrip()
{
    ExcModel exc;
    HxPreset p = factoryPreset();
    p.mode = HX_MODE_MIX2;
    p.input_db = -2.0f;
    p.ax_mix = 6.25f;
    p.output_db = -4.5f;
    p.noise = 2.5f;
    p.mains_hz = 50;
    p.hp_hz = 900.0f;
    p.drive_db = 15.0f;
    p.bias = 0.45f;
    p.thresh_db = -38.0f;
    p.phase_hz = 1100.0f;
    p.oversample = 2;
    p.stereo = HX_STEREO_MS;
    p.bb = 6.5f;
    p.bb_freq = 140.0f;
    p.bands = 3;
    p.split_hz = 3200.0f;
    p.split2_hz = 7000.0f;
    p.hi_mix = 7.5f;
    p.mid_mix = 2.5f;
    p.linear_phase = 1;
    p.lo_drive = 21.5f;
    p.hi_drive = HX_DRIVE_INHERIT;
    p.mid_drive = 14.5f;
    p.lo_thresh = -30.0f;
    p.hi_thresh = -12.0f;
    p.mid_thresh = HX_THRESH_INHERIT;
    p.meter = HX_METER_AX;
    exc.setRawPreset(p);

    exc.savePreset("t1");
    QVERIFY(exc.presets().contains(QStringLiteral("t1")));
    exc.setRawPreset(factoryPreset());
    exc.loadPreset("t1");
    const HxPreset got = exc.rawPreset();
    QCOMPARE(got.mode, (int)HX_MODE_MIX2);
    QCOMPARE(got.meter, (int)HX_METER_AX);
    QCOMPARE(got.mains_hz, 50);
    QCOMPARE(got.oversample, 2);
    QCOMPARE(got.stereo, (int)HX_STEREO_MS);
    QVERIFY(qAbs(got.input_db + 2.0f) < 1e-3);
    QVERIFY(qAbs(got.ax_mix - 6.25f) < 1e-3);
    QVERIFY(qAbs(got.output_db + 4.5f) < 1e-3);
    QVERIFY(qAbs(got.noise - 2.5f) < 1e-3);
    QVERIFY(qAbs(got.hp_hz - 900.0f) < 1e-2);
    QVERIFY(qAbs(got.drive_db - 15.0f) < 1e-2);
    QVERIFY(qAbs(got.bias - 0.45f) < 1e-3);
    QVERIFY(qAbs(got.thresh_db + 38.0f) < 1e-2);
    QVERIFY(qAbs(got.phase_hz - 1100.0f) < 1e-2);
    QVERIFY(qAbs(got.bb - 6.5f) < 1e-3);
    QVERIFY(qAbs(got.bb_freq - 140.0f) < 1e-2);
    QCOMPARE(got.bands, 3);
    QVERIFY(qAbs(got.split_hz - 3200.0f) < 1e-2);
    QVERIFY(qAbs(got.split2_hz - 7000.0f) < 1e-2);
    QVERIFY(qAbs(got.hi_mix - 7.5f) < 1e-3);
    QVERIFY(qAbs(got.mid_mix - 2.5f) < 1e-3);
    QCOMPARE(got.linear_phase, 1);
    QVERIFY(qAbs(got.lo_drive - 21.5f) < 1e-2);
    QCOMPARE(got.hi_drive, HX_DRIVE_INHERIT);
    QVERIFY(qAbs(got.mid_drive - 14.5f) < 1e-2);
    QVERIFY(qAbs(got.lo_thresh + 30.0f) < 1e-2);
    QVERIFY(qAbs(got.hi_thresh + 12.0f) < 1e-2);
    QCOMPARE(got.mid_thresh, HX_THRESH_INHERIT);
}

void GuiTests::sharedRoundTrip()
{
    ExcModel exc;
    HxPreset p = factoryPreset();
    p.mode = HX_MODE_AX;
    p.ax_mix = 4.0f;
    p.noise = 3.0f;
    p.mains_hz = 60;
    p.stereo = HX_STEREO_MS;
    p.bands = 3;
    p.split_hz = 1800.0f;
    p.split2_hz = 4500.0f;
    p.hi_mix = 3.25f;
    p.mid_mix = 8.75f;
    p.linear_phase = 1;
    p.lo_drive = 9.0f;
    p.hi_drive = 27.0f;
    p.mid_drive = 12.0f;
    p.lo_thresh = -18.0f;
    p.hi_thresh = HX_THRESH_INHERIT;
    p.mid_thresh = -24.0f;
    exc.setRawPreset(p);
    exc.setAxMix(5.5);
    HxShared *sh = exc.shared();
    QVERIFY(sh);
    HxPreset got;
    QVERIFY(hx_shared_read_params(sh, &got));
    QCOMPARE(got.mode, (int)HX_MODE_AX);
    QCOMPARE(got.mains_hz, 60);
    QCOMPARE(got.stereo, (int)HX_STEREO_MS);
    QCOMPARE(got.bands, 3);
    QVERIFY(qAbs(got.split_hz - 1800.0f) < 1e-3);
    QVERIFY(qAbs(got.split2_hz - 4500.0f) < 1e-3);
    QVERIFY(qAbs(got.hi_mix - 3.25f) < 1e-3);
    QVERIFY(qAbs(got.mid_mix - 8.75f) < 1e-3);
    QCOMPARE(got.linear_phase, 1);
    QVERIFY(qAbs(got.lo_drive - 9.0f) < 1e-3);
    QVERIFY(qAbs(got.hi_drive - 27.0f) < 1e-3);
    QVERIFY(qAbs(got.mid_drive - 12.0f) < 1e-3);
    QVERIFY(qAbs(got.lo_thresh + 18.0f) < 1e-3);
    QCOMPARE(got.hi_thresh, HX_THRESH_INHERIT);
    QVERIFY(qAbs(got.mid_thresh + 24.0f) < 1e-3);
    QVERIFY(qAbs(got.ax_mix - 5.5f) < 1e-3);
    QVERIFY(qAbs(got.noise - 3.0f) < 1e-3);
}

// The MODEL panel's model API: band topology, per-band overrides with the
// inherit sentinel, the clamp rules and undo/redo/shared-state behaviour.
void GuiTests::modelTuningControls()
{
    ExcModel exc;
    exc.setRawPreset(factoryPreset(), QStringLiteral("vocal"));
    QCOMPARE(exc.bands(), 1);
    QVERIFY(qAbs(exc.splitHz() - 2500.0) < 1e-3);
    QVERIFY(qAbs(exc.split2Hz() - 6000.0) < 1e-3);
    QVERIFY(qAbs(exc.midMix() - 5.0) < 1e-3);
    QVERIFY(qAbs(exc.hiMix() - 5.0) < 1e-3);
    QCOMPARE(exc.stereo(), (int)HX_STEREO_LR);
    QCOMPARE(exc.linearPhase(), 0);
    QVERIFY(exc.loDriveInherit() && exc.hiDriveInherit() && exc.midDriveInherit());
    QVERIFY(exc.loThreshInherit() && exc.hiThreshInherit() && exc.midThreshInherit());
    QVERIFY(qAbs(exc.loDrive() - exc.driveDb()) < 1e-4);
    QVERIFY(qAbs(exc.loThresh() - exc.threshDb()) < 1e-4);

    // invalid values are ignored
    exc.setBands(0); exc.setBands(4); exc.setStereo(2); exc.setLinearPhase(2);
    QCOMPARE(exc.bands(), 1);
    QCOMPARE(exc.stereo(), (int)HX_STEREO_LR);
    QCOMPARE(exc.linearPhase(), 0);

    exc.beginEdit();
    exc.setBands(3);
    exc.setSplitHz(3000.0);
    exc.setSplit2Hz(7000.0);
    exc.setMidMix(6.5);
    exc.setHiMix(8.0);
    exc.setStereo(HX_STEREO_MS);
    exc.setLinearPhase(1);
    exc.endEdit();
    QCOMPARE(exc.bands(), 3);
    QVERIFY(qAbs(exc.splitHz() - 3000.0) < 1e-3);
    QVERIFY(qAbs(exc.split2Hz() - 7000.0) < 1e-3);
    QVERIFY(qAbs(exc.midMix() - 6.5) < 1e-3);
    QVERIFY(qAbs(exc.hiMix() - 8.0) < 1e-3);
    QCOMPARE(exc.stereo(), (int)HX_STEREO_MS);
    QCOMPARE(exc.linearPhase(), 1);
    QVERIFY(exc.loadedPreset().isEmpty());

    // shared mmap carries the new tuning to the plugin
    HxPreset got;
    QVERIFY(hx_shared_read_params(exc.shared(), &got));
    QCOMPARE(got.bands, 3);
    QVERIFY(qAbs(got.split_hz - 3000.0f) < 1e-3);
    QVERIFY(qAbs(got.split2_hz - 7000.0f) < 1e-3);
    QVERIFY(qAbs(got.mid_mix - 6.5f) < 1e-3);
    QVERIFY(qAbs(got.hi_mix - 8.0f) < 1e-3);
    QCOMPARE(got.linear_phase, 1);
    QCOMPARE(got.stereo, (int)HX_STEREO_MS);

    // the whole edit group is one undo step
    exc.undo();
    QCOMPARE(exc.bands(), 1);
    QVERIFY(qAbs(exc.splitHz() - 2500.0) < 1e-3);
    QCOMPARE(exc.linearPhase(), 0);
    exc.redo();
    QCOMPARE(exc.bands(), 3);
    QVERIFY(qAbs(exc.split2Hz() - 7000.0) < 1e-3);

    // split2 ordering rule: a mid/high crossover at or below the low/mid one
    // is raised to min(10000, 2*split)
    exc.setSplit2Hz(1000.0);
    QVERIFY2(qAbs(exc.split2Hz() - 6000.0) < 1e-3,
             qPrintable(QStringLiteral("split2 %1").arg(exc.split2Hz())));
    exc.setSplitHz(8000.0);
    QCOMPARE(exc.split2Hz(), 10000.0);

    // per-band overrides follow the shared value until edited; editing sets
    // the override, shared changes leave it alone, reset returns to inherit
    exc.setDriveDb(15.0);
    QVERIFY(exc.loDriveInherit());
    QVERIFY(qAbs(exc.loDrive() - 15.0) < 1e-3);
    exc.setLoDrive(21.0);
    QVERIFY(!exc.loDriveInherit());
    QVERIFY(qAbs(exc.loDrive() - 21.0) < 1e-3);
    exc.setDriveDb(9.0);
    QVERIFY(qAbs(exc.loDrive() - 21.0) < 1e-3); // override stays
    QVERIFY(qAbs(exc.hiDrive() - 9.0) < 1e-3);  // inherited band follows
    QVERIFY(exc.hiDriveInherit());
    exc.resetBandDrive(0);
    QVERIFY(exc.loDriveInherit());
    QVERIFY(qAbs(exc.loDrive() - 9.0) < 1e-3);

    exc.setMidThresh(-30.0);
    QVERIFY(!exc.midThreshInherit());
    QVERIFY(qAbs(exc.midThresh() + 30.0) < 1e-3);
    exc.setThreshDb(-48.0);
    QVERIFY(qAbs(exc.midThresh() + 30.0) < 1e-3);
    QVERIFY(qAbs(exc.loThresh() + 48.0) < 1e-3);
    exc.resetBandThresh(1);
    QVERIFY(exc.midThreshInherit());
    QVERIFY(qAbs(exc.midThresh() + 48.0) < 1e-3);
    // resetting an already-inherited band is a no-op (no extra undo step)
    const bool hadUndo = exc.canUndo();
    exc.resetBandThresh(1);
    QCOMPARE(exc.canUndo(), hadUndo);

    // clamps: drive 0..30, thresh -60..0, mixes 0..10, split 500..10000
    exc.setLoDrive(99.0);
    exc.setHiThresh(10.0);
    exc.setMidMix(-3.0);
    exc.setHiMix(99.0);
    exc.setSplitHz(10.0);
    QVERIFY(qAbs(exc.loDrive() - 30.0) < 1e-3);
    QVERIFY(qAbs(exc.hiThresh() - 0.0) < 1e-3);
    QVERIFY(qAbs(exc.midMix() - 0.0) < 1e-3);
    QVERIFY(qAbs(exc.hiMix() - 10.0) < 1e-3);
    QVERIFY(qAbs(exc.splitHz() - 500.0) < 1e-3);
    QVERIFY2(exc.split2Hz() >= exc.splitHz(),
             qPrintable(QStringLiteral("split2 %1 < split %2")
                            .arg(exc.split2Hz()).arg(exc.splitHz())));

    // saves/loads through the preset file with the sentinel intact
    const QString path = m_tmp->path() + "/model_roundtrip.exc";
    HxPreset raw = exc.rawPreset();
    QVERIFY(hx_preset_save_file(path.toLocal8Bit().constData(), &raw) == 0);
    HxPreset back;
    char err[256] = "";
    QVERIFY2(hx_preset_parse_file(path.toLocal8Bit().constData(), &back, err, sizeof(err)) == 0, err);
    QCOMPARE(back.bands, raw.bands);
    QVERIFY(qAbs(back.lo_drive - raw.lo_drive) < 1e-3);
    QCOMPARE(back.hi_thresh, raw.hi_thresh);
    QCOMPARE(back.mid_thresh, raw.mid_thresh);
    QCOMPARE(back.mid_drive, raw.mid_drive);
}

void GuiTests::engineTestSource()
{
    ExcModel exc;
    HxPreset p = factoryPreset();
    p.mode = HX_MODE_MIX1;
    p.ax_mix = 6.0f;
    exc.setRawPreset(p);
    exc.play();
    QVERIFY(exc.playing());
    QTRY_VERIFY_WITH_TIMEOUT(exc.engineRunning(), 3000);
    QTRY_VERIFY_WITH_TIMEOUT(exc.levelInL() > -90.0 && exc.levelInR() > -90.0, 3000);
    QTRY_VERIFY_WITH_TIMEOUT(exc.levelOutL() > -95.0 && exc.meterL() > -95.0, 3000);
    QTRY_VERIFY_WITH_TIMEOUT(exc.levelAxL() > -115.0, 3000);
    // the engine reads params live: change output gain and it keeps running
    exc.setOutputDb(-12.0);
    QTest::qWait(150);
    QVERIFY(exc.engineRunning());
    exc.stop();
    QVERIFY(!exc.playing());
    QTRY_VERIFY_WITH_TIMEOUT(!exc.engineRunning(), 3000);
}

void GuiTests::playerArgsReadStdin()
{
    /* The production paplay argument list must not pass "-" as a file: on
     * modern PipeWire PulseAudio paplay treats it as a literal path, fails
     * "open(): No such file or directory" and the preview engine stops
     * immediately. Hold out the test hook and intercept the real paplay. */
    const QByteArray oldPath = qgetenv("PATH");
    const QString bin = m_tmp->path() + QStringLiteral("/bin");
    QVERIFY(QDir().mkpath(bin));
    const QString argsFile = m_tmp->path() + QStringLiteral("/paplay.args");
    QFile s(bin + QStringLiteral("/paplay"));
    QVERIFY(s.open(QIODevice::WriteOnly));
    s.write("#!/bin/sh\n"
            "printf '%s\\n' \"$@\" > \"$HX_PA_ARGS\"\n"
            "cat > /dev/null\n");
    s.close();
    QVERIFY(QFile::setPermissions(bin + QStringLiteral("/paplay"),
                                  s.permissions() | QFileDevice::ExeOwner));
    qputenv("PATH", (bin + QStringLiteral(":") + QString::fromLocal8Bit(oldPath)).toUtf8());
    qputenv("HX_PA_ARGS", argsFile.toUtf8());
    qunsetenv("HURUEXCITER_PLAYER");

    ExcModel exc;
    exc.play();
    QVERIFY(exc.playing());
    QTRY_VERIFY_WITH_TIMEOUT(exc.engineRunning(), 3000);
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(argsFile), 3000);
    QFile af(argsFile);
    QVERIFY(af.open(QIODevice::ReadOnly));
    const QStringList args = QString::fromLocal8Bit(af.readAll())
                                 .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    QVERIFY2(!args.contains(QStringLiteral("-")),
             qPrintable(QStringLiteral("paplay got trailing '-': %1").arg(args.join(QLatin1Char(' ')))));
    QVERIFY(args.contains(QStringLiteral("--raw")));
    QVERIFY(args.contains(QStringLiteral("--format=float32le")));
    QVERIFY(args.contains(QStringLiteral("--channels=2")));
    exc.stop();
    QTRY_VERIFY_WITH_TIMEOUT(!exc.engineRunning(), 3000);

    qputenv("PATH", oldPath);
    qunsetenv("HX_PA_ARGS");
    qputenv("HURUEXCITER_PLAYER", "null");
}

void GuiTests::playerExitReportsFailure()
{
    /* A dying output child must end preview cleanly with a status message,
     * not take the GUI down with SIGPIPE or leave playing stuck on. */
    const QString player = m_tmp->path() + QStringLiteral("/dead-player");
    QFile s(player);
    QVERIFY(s.open(QIODevice::WriteOnly));
    s.write("#!/bin/sh\nsleep 0.05\necho boom >&2\nexit 1\n");
    s.close();
    QVERIFY(QFile::setPermissions(player, s.permissions() | QFileDevice::ExeOwner));
    /* Use the custom-player hook for this test; ExcEngine sends no arguments
     * to HURUEXCITER_PLAYER, so the script is the output sink. */
    qputenv("HURUEXCITER_PLAYER", player.toUtf8());
    ExcModel exc;
    exc.play();
    QVERIFY(exc.playing());
    QTRY_VERIFY_WITH_TIMEOUT(!exc.playing(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(exc.status().contains(QStringLiteral("playback failed")), 3000);
    QVERIFY(exc.status().contains(QStringLiteral("playback failed")));
    QVERIFY(!exc.engineRunning());
    qputenv("HURUEXCITER_PLAYER", "null");
}

void GuiTests::decoderStallReportsFailure()
{
    /* A decoder that stays alive (Running) but produces no audio — e.g.
     * after a chain restart took the input away mid-decode — must end
     * playback with a visible failure instead of spinning forever in
     * readBlockFromDecoder with `playing` stuck and no status. */
    const QByteArray oldPath = qgetenv("PATH");
    const QString bin = m_tmp->path() + QStringLiteral("/bin");
    QVERIFY(QDir().mkpath(bin));
    QFile s(bin + QStringLiteral("/ffmpeg"));
    QVERIFY(s.open(QIODevice::WriteOnly));
    s.write("#!/bin/sh\n"
            "sleep 30\n");
    s.close();
    QVERIFY(QFile::setPermissions(bin + QStringLiteral("/ffmpeg"),
                                  s.permissions() | QFileDevice::ExeOwner));
    qputenv("PATH", (bin + QStringLiteral(":") + QString::fromLocal8Bit(oldPath)).toUtf8());

    ExcModel exc;
    exc.setSourceFile(m_tmp->path() + QStringLiteral("/song.wav"));
    exc.play();
    QVERIFY(exc.playing());
    /* ~3 s stall budget + teardown: must give up well inside 8 s. */
    QTRY_VERIFY_WITH_TIMEOUT(!exc.playing(), 8000);
    QVERIFY2(exc.status().contains(QStringLiteral("playback failed")),
             qPrintable(exc.status()));
    QVERIFY(!exc.engineRunning());

    qputenv("PATH", oldPath);
}

void GuiTests::engineFileSource()
{
    const QString raw = m_tmp->path() + "/in.raw";
    const QString wav = m_tmp->path() + "/in.wav";
    QFile f(raw);
    QVERIFY(f.open(QIODevice::WriteOnly));
    for (int i = 0; i < 48000; ++i) {
        const float v = 0.2f * sinf(2.0f * 3.14159265f * 1000.0f * i / 48000.0f);
        f.write(reinterpret_cast<const char *>(&v), sizeof(v));
        f.write(reinterpret_cast<const char *>(&v), sizeof(v));
    }
    f.close();
    QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-y", "-f", "f32le", "-ar", "48000",
                                          "-ac", "2", "-i", raw, "-c:a", "pcm_s16le", wav}), 0);

    ExcModel exc;
    exc.setSourceFile(wav);
    QCOMPARE(exc.sourceLabel(), QStringLiteral("in.wav"));
    exc.play();
    QTRY_VERIFY_WITH_TIMEOUT(exc.engineRunning(), 3000);
    QTRY_VERIFY_WITH_TIMEOUT(exc.levelInL() > -40.0, 4000);
    QVERIFY(exc.levelOutL() > -60.0);
    exc.stop();
    QTRY_VERIFY_WITH_TIMEOUT(!exc.engineRunning(), 3000);
}

void GuiTests::engineShortReads()
{
    const QString raw = m_tmp->path() + QStringLiteral("/short.raw");
    QFile f(raw);
    QVERIFY(f.open(QIODevice::WriteOnly));
    for (int i = 0; i < 1024; ++i) {
        const float v = 0.2f * sinf(2.0f * 3.14159265f * 1000.0f * i / 48000.0f);
        f.write(reinterpret_cast<const char *>(&v), sizeof(v));
        f.write(reinterpret_cast<const char *>(&v), sizeof(v));
    }
    f.close();

    const QByteArray oldPath = qgetenv("PATH");
    const QString bin = m_tmp->path() + QStringLiteral("/bin");
    QVERIFY(QDir().mkpath(bin));
    QFile s(bin + QStringLiteral("/ffmpeg"));
    QVERIFY(s.open(QIODevice::WriteOnly));
    s.write("#!/bin/sh\n"
            "while :; do\n"
            "  dd if=\"$HX_FAKE_RAW\" of=/dev/stdout bs=1000 count=1 status=none\n"
            "  sleep 0.01\n"
            "done\n");
    s.close();
    QVERIFY(QFile::setPermissions(bin + QStringLiteral("/ffmpeg"),
                                  s.permissions() | QFileDevice::ExeOwner));
    qputenv("PATH", (bin + QStringLiteral(":") + QString::fromLocal8Bit(oldPath)).toUtf8());
    qputenv("HX_FAKE_RAW", raw.toUtf8());

    ExcModel exc;
    exc.setSourceFile(m_tmp->path() + QStringLiteral("/song.wav"));
    exc.play();
    QTRY_VERIFY_WITH_TIMEOUT(exc.engineRunning(), 4000);
    /* 0.2 amplitude sine -> -16.99 dBFS; a short-read overrun garbles it */
    QTRY_VERIFY_WITH_TIMEOUT(exc.levelInL() > -20.0 && exc.levelInL() < -14.0, 5000);
    exc.stop();
    QTRY_VERIFY_WITH_TIMEOUT(!exc.engineRunning(), 3000);

    qputenv("PATH", oldPath);
    qunsetenv("HX_FAKE_RAW");
}

void GuiTests::invalidSourceStopsPlayback()
{
    ExcModel exc;
    exc.setSourceFile(m_tmp->path() + "/does-not-exist.wav");
    exc.play();
    QVERIFY(exc.playing());
    QTRY_VERIFY_WITH_TIMEOUT(!exc.playing(), 5000);
    QVERIFY2(exc.status().contains(QStringLiteral("failed")), qPrintable(exc.status()));
    QVERIFY(!exc.engineRunning());
}

void GuiTests::statusCommandIsReadOnly()
{
    char path[512];
    QVERIFY(hx_shared_default_path(path, sizeof(path)) == 0);
    HxShared *sh = hx_shared_open(path, 1);
    QVERIFY(sh);
    HxPreset p = factoryPreset();
    p.mode = HX_MODE_AX;
    p.ax_mix = 1.25f;
    p.output_db = 6.5f;
    p.noise = 8.0f;
    p.mains_hz = 60;
    hx_shared_write_params(sh, &p);
    hx_shared_close(sh);

    QProcess proc;
    proc.start(QCoreApplication::applicationDirPath() + QStringLiteral("/huruexciter-gui"),
               QStringList{QStringLiteral("--status")});
    QVERIFY(proc.waitForFinished(5000));
    QCOMPARE(proc.exitCode(), 0);
    const QString out = QString::fromLocal8Bit(proc.readAllStandardOutput());
    QVERIFY2(out.contains(QStringLiteral("mode ax")), qPrintable(out));
    QVERIFY2(out.contains(QStringLiteral("preset custom")), qPrintable(out));

    sh = hx_shared_open(path, 0);
    QVERIFY(sh);
    HxPreset got;
    QVERIFY(hx_shared_read_params(sh, &got));
    hx_shared_close(sh);
    QCOMPARE(got.mode, (int)HX_MODE_AX);
    QCOMPARE(got.mains_hz, 60);
    QVERIFY(qAbs(got.ax_mix - 1.25f) < 1e-4);
    QVERIFY(qAbs(got.output_db - 6.5f) < 1e-4);
    QVERIFY(qAbs(got.noise - 8.0f) < 1e-4);
}

void GuiTests::themeWatcherReloads()
{
    const QString dirPath = m_tmp->path() + QStringLiteral("/theme");
    QVERIFY(QDir().mkpath(dirPath));
    const auto writeColors = [&dirPath](const char *accent) {
        QFile f(dirPath + QStringLiteral("/colors.toml"));
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(QStringLiteral("accent = \"%1\"\nbackground = \"#010203\"\n")
                    .arg(QString::fromLatin1(accent)).toUtf8());
        f.close();
    };
    writeColors("#112233");
    Theme theme(dirPath);
    QCOMPARE(theme.accent(), QStringLiteral("#112233"));
    writeColors("#445566");
    QTRY_COMPARE_WITH_TIMEOUT(theme.accent(), QStringLiteral("#445566"), 3000);
}

void GuiTests::pollStaleRunning()
{
    ExcModel exc;
    HxShared *sh = exc.shared();
    QVERIFY(sh);
    const auto publishLive = [sh](unsigned at) {
        __atomic_store_n(&sh->pseq, at + 1, __ATOMIC_RELEASE);
        sh->running = 1;
        for (int c = 0; c < HX_MAX_CH; ++c) {
            sh->in_level_db[c] = -12.0f;
            sh->out_level_db[c] = -12.0f;
            sh->ax_level_db[c] = -24.0f;
            sh->in_peak_db[c] = -6.0f;
            sh->out_peak_db[c] = -6.0f;
            sh->ax_peak_db[c] = -18.0f;
        }
        __atomic_store_n(&sh->pseq, at + 2, __ATOMIC_RELEASE);
    };

    unsigned base = __atomic_load_n(&sh->pseq, __ATOMIC_RELAXED) & ~1u;
    publishLive(base);
    QVERIFY(QMetaObject::invokeMethod(&exc, "poll", Qt::DirectConnection));
    QVERIFY(exc.engineRunning());
    QVERIFY(qAbs(exc.levelInL() + 12.0) < 0.01);

    /* Publisher clears running without a final pseq bump. */
    sh->running = 0;
    QVERIFY(QMetaObject::invokeMethod(&exc, "poll", Qt::DirectConnection));
    QVERIFY(!exc.engineRunning());
    QVERIFY(qAbs(exc.levelInL() + 120.0) < 0.01);

    /* Live again, then a publisher killed inside the odd seqlock window. */
    base = __atomic_load_n(&sh->pseq, __ATOMIC_RELAXED) & ~1u;
    publishLive(base);
    QVERIFY(QMetaObject::invokeMethod(&exc, "poll", Qt::DirectConnection));
    QVERIFY(exc.engineRunning());
    __atomic_store_n(&sh->pseq, base + 3, __ATOMIC_RELEASE);
    QVERIFY(QMetaObject::invokeMethod(&exc, "poll", Qt::DirectConnection));
    QVERIFY(exc.engineRunning()); /* first sighting just records the odd value */
    QVERIFY(QMetaObject::invokeMethod(&exc, "poll", Qt::DirectConnection));
    QVERIFY(!exc.engineRunning());
    QVERIFY(qAbs(exc.levelInL() + 120.0) < 0.01);

    /* Odd pseq with running already cleared: stop is immediate, not
     * after the two-consecutive-poll wait below. */
    base = __atomic_load_n(&sh->pseq, __ATOMIC_RELAXED) & ~1u;
    publishLive(base);
    QVERIFY(QMetaObject::invokeMethod(&exc, "poll", Qt::DirectConnection));
    QVERIFY(exc.engineRunning());
    sh->running = 0;
    __atomic_store_n(&sh->pseq, base + 3, __ATOMIC_RELEASE);
    QVERIFY(QMetaObject::invokeMethod(&exc, "poll", Qt::DirectConnection));
    QVERIFY(!exc.engineRunning());
    QVERIFY(qAbs(exc.levelInL() + 120.0) < 0.01);
}

void GuiTests::chainToggleDryRun()
{
    const QByteArray oldPath = qgetenv("PATH");
    const QString bin = m_tmp->path() + "/bin";
    QVERIFY(QDir().mkpath(bin));
    const QString ctl = bin + "/huruexciter-ctl";
    QFile s(ctl);
    QVERIFY(s.open(QIODevice::WriteOnly));
    s.write("#!/bin/sh\n"
            "conf=\"$XDG_CONFIG_HOME/pipewire/pipewire.conf.d/90-huruexciter-sink.conf\"\n"
            "case \"$1\" in\n"
            "  status) byp=no; [ -f \"$(dirname \"$conf\")/bypassed.marker\" ] && byp=yes; inp=system; [ -f \"$(dirname \"$conf\")/input.marker\" ] && inp=$(cat \"$(dirname \"$conf\")/input.marker\"); if [ -f \"$conf\" ]; then echo \"conf:     $conf\"; else echo \"conf:     (none)\"; fi; echo \"target:   dryrun.sink\"; echo \"input:    $inp\"; echo \"bypassed: $byp\" ;;\n"
            "  on) mkdir -p \"$(dirname \"$conf\")\"; rm -f \"$(dirname \"$conf\")/bypassed.marker\"; echo x > \"$conf\"; echo \"huruexciter chain enabled\" ;;\n"
            "  off) rm -f \"$conf\" \"$(dirname \"$conf\")/bypassed.marker\"; echo \"removed huruexciter config\" ;;\n"
            "  bypass) mkdir -p \"$(dirname \"$conf\")\"; touch \"$(dirname \"$conf\")/bypassed.marker\"; echo \"bypassed: all streams go straight to hardware\" ;;\n"
            "  use) rm -f \"$(dirname \"$conf\")/bypassed.marker\"; echo \"default sink -> huruexciter\" ;;\n"
            "  sources) if [ -n \"${SRC_LIST:-}\" ] && [ -f \"$SRC_LIST\" ]; then cat \"$SRC_LIST\"; else printf 'alsa_input.pci.hw-mic\\tBuilt-in Microphone\\n'; fi ;;\n"
            "  sinks) printf 'dryrun.sink\\tDry-run Sink\\n' ;;\n"
            "  input) mkdir -p \"$(dirname \"$conf\")\"; printf '%s' \"$2\" > \"$(dirname \"$conf\")/input.marker\"; echo \"input -> $2 (chain restarting)\" ;;\n"
            "  output) echo \"output -> $2 (chain restarting)\" ;;\n"
            "esac\n");
    s.close();
    s.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    qputenv("PATH", (bin + ":" + QString::fromLocal8Bit(oldPath)).toUtf8());

    ExcModel exc;
    QTRY_VERIFY_WITH_TIMEOUT(!exc.chainOn(), 2000);
    QVERIFY(!exc.chainBusy());

    exc.toggleChain();
    QTRY_VERIFY_WITH_TIMEOUT(exc.chainOn() && !exc.chainBusy(), 3000);
    exc.play();
    QVERIFY(!exc.playing());
    QVERIFY(exc.status().contains(QStringLiteral("chain is on")));

    exc.toggleChainBypass();
    QTRY_VERIFY_WITH_TIMEOUT(exc.chainBypassed() && exc.chainOn() && !exc.chainBusy(), 3000);
    QVERIFY(exc.status().contains(QStringLiteral("bypassed: all streams")));
    exc.toggleChainBypass();
    QTRY_VERIFY_WITH_TIMEOUT(!exc.chainBypassed() && !exc.chainBusy(), 3000);

    QTRY_VERIFY_WITH_TIMEOUT(exc.inputLabels().size() >= 2 && exc.outputLabels().size() >= 1, 3000);
    QCOMPARE(exc.input(), QStringLiteral("System audio (huruexciter.sink)"));
    QCOMPARE(exc.inputIndex(), 0);
    QCOMPARE(exc.inputRaw(), QStringLiteral("system"));
    QTRY_VERIFY_WITH_TIMEOUT(exc.outputIndex() == 0, 3000);
    QTRY_COMPARE_WITH_TIMEOUT(exc.output(), QStringLiteral("Dry-run Sink"), 3000);
    exc.setInputIndex(1);
    QCOMPARE(exc.input(), QStringLiteral("Built-in Microphone"));
    QCOMPARE(exc.inputIndex(), 1);
    QCOMPARE(exc.inputRaw(), QStringLiteral("alsa_input.pci.hw-mic"));
    QTRY_VERIFY_WITH_TIMEOUT(!exc.chainBusy(), 3000);
    QVERIFY(exc.status().contains(QStringLiteral("input -> alsa_input.pci.hw-mic")));
    const QString listFile = m_tmp->path() + "/sources.list";
    QFile lf(listFile);
    QVERIFY(lf.open(QIODevice::WriteOnly));
    lf.write("alsa_output.pci.hw-speakers.monitor\tMonitor of Built-in Speakers\n");
    lf.close();
    qputenv("SRC_LIST", listFile.toUtf8());
    exc.refreshDevices();
    QTRY_VERIFY_WITH_TIMEOUT(
        exc.inputLabels().contains(QStringLiteral("alsa_input.pci.hw-mic (not present)")), 3000);
    QCOMPARE(exc.inputIndex(),
             exc.inputLabels().indexOf(QStringLiteral("alsa_input.pci.hw-mic (not present)")));
    qunsetenv("SRC_LIST");
    exc.refreshDevices();
    QTRY_VERIFY_WITH_TIMEOUT(exc.inputLabels().size() >= 2, 3000);
    exc.setInputIndex(0);
    QTRY_VERIFY_WITH_TIMEOUT(!exc.chainBusy(), 3000);
    QCOMPARE(exc.inputRaw(), QStringLiteral("system"));

    exc.toggleChain();
    QTRY_VERIFY_WITH_TIMEOUT(!exc.chainOn() && !exc.chainBusy(), 3000);

    qputenv("PATH", oldPath);
}

void GuiTests::rackedLocksRouting()
{
    const QByteArray oldPath = qgetenv("PATH");
    const QString bin = m_tmp->path() + "/bin";
    QVERIFY(QDir().mkpath(bin));
    auto writeStub = [&bin](const QString &name, const QString &body) {
        QFile f(bin + "/" + name);
        QVERIFY2(f.open(QIODevice::WriteOnly), qPrintable(name));
        f.write(body.toLatin1());
        f.close();
        QVERIFY(QFile::setPermissions(bin + "/" + name,
                                      QFileInfo(bin + "/" + name).permissions()
                                          | QFileDevice::ExeOwner));
    };
    writeStub(QStringLiteral("hururack"),
              "#!/bin/sh\nif [ \"$1\" = --slot-of ]; then echo 0; exit 0; fi\nexit 1\n");
    writeStub(QStringLiteral("hururack-ctl"),
              "#!/bin/sh\n"
              "case \"$1\" in\n"
              "  status) printf 'conf:     /tmp/90-hururack-sink.conf\\ntarget:   dryrun.sink\\ninput:    system\\nbypassed: no\\n' ;;\n"
              "esac\n");
    qputenv("PATH", (bin + ":" + QString::fromLocal8Bit(oldPath)).toUtf8());

    ExcModel exc;
    QTRY_VERIFY_WITH_TIMEOUT(exc.racked(), 3000);
    QCOMPARE(exc.rackSlot(), 0);
    QTRY_VERIFY_WITH_TIMEOUT(exc.chainOn(), 3000);

    writeStub(QStringLiteral("hururack"), "#!/bin/sh\nexit 1\n");
    writeStub(QStringLiteral("huruexciter-ctl"),
              "#!/bin/sh\n"
              "case \"$1\" in\n"
              "  status) printf 'conf:     (none)\\ntarget:   dryrun.sink\\ninput:    system\\nbypassed: no\\n' ;;\n"
              "  sources) printf 'alsa_input.pci.hw-mic\\tBuilt-in Microphone\\n' ;;\n"
              "  sinks) printf 'dryrun.sink\\tDry-run Sink\\n' ;;\n"
              "esac\n");
    QTRY_VERIFY_WITH_TIMEOUT(!exc.racked(), 5000);
    QCOMPARE(exc.rackSlot(), -1);
    QTRY_VERIFY_WITH_TIMEOUT(!exc.chainOn(), 3000);

    qputenv("PATH", oldPath);
}

QTEST_MAIN(GuiTests)
#include "gui_tests.moc"
