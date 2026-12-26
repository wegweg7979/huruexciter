// QML wiring: load the real Main.qml offscreen and drive the hardware-face
// controls with mouse events: selector option clicks, knob drags, VU meter
// bindings, device pickers and the racked routing lock.
#include <QtTest>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlExpression>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include "excmodel.h"
#include "theme.h"

static QQuickItem *findByName(QQuickItem *root, const QString &name)
{
    if (!root) return nullptr;
    if (root->objectName() == name) return root;
    for (QQuickItem *c : root->childItems()) {
        if (QQuickItem *f = findByName(c, name)) return f;
    }
    return nullptr;
}

static void clickItem(QQuickWindow *window, QQuickItem *item)
{
    const QPointF p = item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, p.toPoint());
    QTest::qWait(80);
}

static HxPreset factoryPreset()
{
    HxPreset p;
    hx_preset_default(&p);
    return p;
}

static void setEnv(QTemporaryDir &tmp)
{
    qputenv("XDG_CONFIG_HOME", (tmp.path() + "/config").toUtf8());
    qputenv("XDG_RUNTIME_DIR", tmp.path().toUtf8());
    qunsetenv("HURUEXCITER_SHARED");
}

class QmlWiringTests : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void hardwarePanelPresent();
    void clickModeAndMeterSelectors();
    void knobsDriveModel();
    void knobWholeCellDrags();
    void selectorKnobDrags();
    void modelPanelEditsModel();
    void footerStatusVisible();
    void demoMetersFollowSelection();
    void devicePickersFollowModel();
    void rackedLocksPickers();
};

void QmlWiringTests::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
}

void QmlWiringTests::hardwarePanelPresent()
{
    QTemporaryDir tmp;
    setEnv(tmp);
    ExcModel exc;
    exc.setRawPreset(factoryPreset());

    Theme theme(QStringLiteral("/nonexistent"));
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("exc"), &exc);
    engine.load(QUrl::fromLocalFile(QStringLiteral(HURUEXCITER_SOURCE_DIR "/src/gui/Main.qml")));
    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml failed to load");
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    QVERIFY(window);
    window->resize(1080, 760);
    window->show();
    QTest::qWait(300);

    QQuickItem *root = window->contentItem();
    for (const char *name : { "hardwarePanel", "vuMeterL", "vuMeterR", "modeSelector",
                              "meterSelector", "inputKnob", "axMixKnob", "outputKnob",
                              "mainsSelector", "noiseKnob", "analogBox", "chainButton",
                              "bypassButton", "playButton", "inputPicker", "outputPicker",
                              "devicesRefresh" }) {
        QVERIFY2(findByName(root, QString::fromLatin1(name)), name);
    }
    QVERIFY(findByName(root, QStringLiteral("modeSelectorOption0")));
    QVERIFY(findByName(root, QStringLiteral("modeSelectorOption3")));
    QVERIFY(findByName(root, QStringLiteral("meterSelectorOption2")));
    QVERIFY(findByName(root, QStringLiteral("mainsSelectorOption1")));
}

void QmlWiringTests::clickModeAndMeterSelectors()
{
    QTemporaryDir tmp;
    setEnv(tmp);
    ExcModel exc;
    exc.setRawPreset(factoryPreset());

    Theme theme(QStringLiteral("/nonexistent"));
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("exc"), &exc);
    engine.load(QUrl::fromLocalFile(QStringLiteral(HURUEXCITER_SOURCE_DIR "/src/gui/Main.qml")));
    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml failed to load");
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    QVERIFY(window);
    window->resize(1080, 760);
    window->show();
    QTest::qWait(300);

    QQuickItem *root = window->contentItem();
    QQuickItem *axKnob = findByName(root, QStringLiteral("axMixKnob"));
    QVERIFY(axKnob);
    QVERIFY(axKnob->property("enabledFlag").toBool());

    clickItem(window, findByName(root, QStringLiteral("modeSelectorOption2")));
    QCOMPARE(exc.mode(), (int)HX_MODE_MIX2);
    HxPreset got;
    QVERIFY(hx_shared_read_params(exc.shared(), &got));
    QCOMPARE(got.mode, (int)HX_MODE_MIX2);
    QVERIFY(axKnob->property("enabledFlag").toBool());

    clickItem(window, findByName(root, QStringLiteral("modeSelectorOption3")));
    QCOMPARE(exc.mode(), (int)HX_MODE_AX);
    QVERIFY2(!axKnob->property("enabledFlag").toBool(), "AX MIX must dim in AX mode");

    clickItem(window, findByName(root, QStringLiteral("modeSelectorOption0")));
    QCOMPARE(exc.mode(), (int)HX_MODE_BP);
    QVERIFY(!axKnob->property("enabledFlag").toBool());

    clickItem(window, findByName(root, QStringLiteral("modeSelectorOption1")));
    QCOMPARE(exc.mode(), (int)HX_MODE_MIX1);
    QVERIFY(axKnob->property("enabledFlag").toBool());

    clickItem(window, findByName(root, QStringLiteral("meterSelectorOption0")));
    QCOMPARE(exc.meterMode(), (int)HX_METER_IN);
    clickItem(window, findByName(root, QStringLiteral("meterSelectorOption2")));
    QCOMPARE(exc.meterMode(), (int)HX_METER_AX);
    QVERIFY(hx_shared_read_params(exc.shared(), &got));
    QCOMPARE(got.meter, (int)HX_METER_AX);

    clickItem(window, findByName(root, QStringLiteral("mainsSelectorOption1")));
    QCOMPARE(exc.mainsHz(), 50);
    clickItem(window, findByName(root, QStringLiteral("mainsSelectorOption2")));
    QCOMPARE(exc.mainsHz(), 60);
    clickItem(window, findByName(root, QStringLiteral("mainsSelectorOption0")));
    QCOMPARE(exc.mainsHz(), 0);
}

void QmlWiringTests::knobsDriveModel()
{
    QTemporaryDir tmp;
    setEnv(tmp);
    ExcModel exc;
    exc.setRawPreset(factoryPreset());

    Theme theme(QStringLiteral("/nonexistent"));
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("exc"), &exc);
    engine.load(QUrl::fromLocalFile(QStringLiteral(HURUEXCITER_SOURCE_DIR "/src/gui/Main.qml")));
    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml failed to load");
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    QVERIFY(window);
    window->resize(1080, 760);
    window->show();
    QTest::qWait(300);

    QQuickItem *root = window->contentItem();
    QQuickItem *area = findByName(root, QStringLiteral("inputKnobArea"));
    QVERIFY2(area, "inputKnobArea not found");
    const QPointF c = area->mapToScene(QPointF(area->width() / 2, area->height() / 2));
    const QPoint up((int)c.x(), (int)(c.y() - 50));
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QTest::qWait(40);
    QTest::mouseMove(window, up);
    QTest::qWait(80);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, up);
    QTest::qWait(120);

    QVERIFY2(exc.inputDb() > 2.0, qPrintable(QString("inputDb %1").arg(exc.inputDb())));
    HxPreset got;
    QVERIFY(hx_shared_read_params(exc.shared(), &got));
    QVERIFY(qAbs(got.input_db - (float)exc.inputDb()) < 0.01f);
    QVERIFY(exc.canUndo());
    exc.undo();
    QVERIFY(qAbs(exc.inputDb()) < 0.05);
    QVERIFY(!exc.canUndo());

    QQuickItem *noiseArea = findByName(root, QStringLiteral("noiseKnobArea"));
    QVERIFY2(noiseArea, "noiseKnobArea not found");
    const QPointF nc = noiseArea->mapToScene(QPointF(noiseArea->width() / 2, noiseArea->height() / 2));
    const QPoint nup((int)nc.x(), (int)(nc.y() - 40));
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, nc.toPoint());
    QTest::qWait(40);
    QTest::mouseMove(window, nup);
    QTest::qWait(80);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, nup);
    QTest::qWait(120);
    QVERIFY2(exc.noise() > 0.5, qPrintable(QString("noise %1").arg(exc.noise())));
}

void QmlWiringTests::knobWholeCellDrags()
{
    QTemporaryDir tmp;
    setEnv(tmp);
    ExcModel exc;
    exc.setRawPreset(factoryPreset());

    Theme theme(QStringLiteral("/nonexistent"));
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("exc"), &exc);
    engine.load(QUrl::fromLocalFile(QStringLiteral(HURUEXCITER_SOURCE_DIR "/src/gui/Main.qml")));
    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml failed to load");
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    QVERIFY(window);
    window->resize(1080, 760);
    window->show();
    QTest::qWait(300);

    QQuickItem *root = window->contentItem();
    QQuickItem *knob = findByName(root, QStringLiteral("inputKnob"));
    QVERIFY2(knob, "inputKnob not found");
    const QPointF labelPoint = knob->mapToScene(QPointF(knob->width() / 2, 8));
    const QPoint up((int)labelPoint.x(), (int)labelPoint.y() - 30);
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, labelPoint.toPoint());
    QTest::qWait(40);
    QTest::mouseMove(window, up);
    QTest::qWait(80);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, up);
    QTest::qWait(120);
    QVERIFY2(exc.inputDb() > 2.0,
             qPrintable(QStringLiteral("label-area drag did not move inputDb: %1").arg(exc.inputDb())));
    QVERIFY(exc.canUndo());
}

void QmlWiringTests::selectorKnobDrags()
{
    QTemporaryDir tmp;
    setEnv(tmp);
    ExcModel exc;
    exc.setRawPreset(factoryPreset());
    QCOMPARE(exc.mode(), (int)HX_MODE_MIX1);

    Theme theme(QStringLiteral("/nonexistent"));
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("exc"), &exc);
    engine.load(QUrl::fromLocalFile(QStringLiteral(HURUEXCITER_SOURCE_DIR "/src/gui/Main.qml")));
    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml failed to load");
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    QVERIFY(window);
    window->resize(1080, 760);
    window->show();
    QTest::qWait(300);

    QQuickItem *root = window->contentItem();
    QQuickItem *dial = findByName(root, QStringLiteral("modeSelectorDial"));
    QVERIFY2(dial, "modeSelectorDial not found");
    const QPointF c = dial->mapToScene(QPointF(dial->width() / 2, dial->height() / 2));
    const QPoint up((int)c.x(), (int)c.y() - 30);
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QTest::qWait(40);
    QTest::mouseMove(window, up);
    QTest::qWait(80);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, up);
    QTest::qWait(120);
    QCOMPARE(exc.mode(), (int)HX_MODE_MIX2);

    /* A plain click on the dial still advances one detent. */
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QTest::qWait(120);
    QCOMPARE(exc.mode(), (int)HX_MODE_AX);

    /* A sub-threshold wiggle (12px, rounds to no detent) still counts as a
     * click on release, not a swallowed drag. */
    const QPoint tinyUp((int)c.x(), (int)c.y() - 12);
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QTest::qWait(40);
    QTest::mouseMove(window, tinyUp);
    QTest::qWait(80);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, tinyUp);
    QTest::qWait(120);
    QCOMPARE(exc.mode(), (int)HX_MODE_BP);
}

// The MODEL button opens the model-tuning popup; its selectors and knobs
// drive the model (bands topology, stereo, linear-phase, crossovers, mixes,
// per-band overrides with double-click undo to inherit).
void QmlWiringTests::modelPanelEditsModel()
{
    QTemporaryDir tmp;
    setEnv(tmp);
    ExcModel exc;
    exc.setRawPreset(factoryPreset());

    Theme theme(QStringLiteral("/nonexistent"));
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("exc"), &exc);
    engine.load(QUrl::fromLocalFile(QStringLiteral(HURUEXCITER_SOURCE_DIR "/src/gui/Main.qml")));
    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml failed to load");
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    QVERIFY(window);
    window->resize(1080, 760);
    window->show();
    QTest::qWait(300);

    QQuickItem *root = window->contentItem();
    QQuickItem *modelButton = findByName(root, QStringLiteral("modelButton"));
    QVERIFY2(modelButton, "modelButton not found");

    clickItem(window, modelButton);
    QTest::qWait(150);
    QQuickItem *bandsOpt2 = findByName(root, QStringLiteral("bandsSelectorOption2"));
    QVERIFY2(bandsOpt2, "bandsSelectorOption2 not found in the model popup");
    QQuickItem *splitKnob = findByName(root, QStringLiteral("splitKnob"));
    QQuickItem *split2Knob = findByName(root, QStringLiteral("split2Knob"));
    QQuickItem *midMixKnob = findByName(root, QStringLiteral("midMixKnob"));
    QQuickItem *hiMixKnob = findByName(root, QStringLiteral("hiMixKnob"));
    QVERIFY(splitKnob && split2Knob && midMixKnob && hiMixKnob);
    // bands = 1: split hidden, the per-band mix knobs dimmed
    QVERIFY(!splitKnob->isVisible());
    QVERIFY(!hiMixKnob->property("enabledFlag").toBool());
    QVERIFY(!midMixKnob->property("enabledFlag").toBool());

    clickItem(window, bandsOpt2);
    QTest::qWait(120);
    QCOMPARE(exc.bands(), 3);
    QVERIFY(splitKnob->isVisible());
    QVERIFY(split2Knob->isVisible());
    QVERIFY(hiMixKnob->property("enabledFlag").toBool());
    QVERIFY(midMixKnob->property("enabledFlag").toBool());
    HxPreset got;
    QVERIFY(hx_shared_read_params(exc.shared(), &got));
    QCOMPARE(got.bands, 3);

    clickItem(window, findByName(root, QStringLiteral("linearSelectorOption1")));
    QCOMPARE(exc.linearPhase(), 1);
    clickItem(window, findByName(root, QStringLiteral("stereoSelectorOption1")));
    QCOMPARE(exc.stereo(), (int)HX_STEREO_MS);

    // drag split (whole cell: grab the label area) upward
    {
        const QPointF p = splitKnob->mapToScene(QPointF(splitKnob->width() / 2, 8));
        const QPoint up((int)p.x(), (int)p.y() - 30);
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, p.toPoint());
        QTest::qWait(40);
        QTest::mouseMove(window, up);
        QTest::qWait(80);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, up);
        QTest::qWait(120);
    }
    QVERIFY2(exc.splitHz() > 2500.0,
             qPrintable(QStringLiteral("split drag did not move splitHz: %1").arg(exc.splitHz())));

    // per-band override knob: drag sets the override, double-click clears it
    QQuickItem *hiDriveKnob = findByName(root, QStringLiteral("hiDriveKnob"));
    QVERIFY2(hiDriveKnob, "hiDriveKnob not found");
    {
        const QPointF p = hiDriveKnob->mapToScene(QPointF(hiDriveKnob->width() / 2, 40));
        const QPoint up((int)p.x(), (int)p.y() - 30);
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, p.toPoint());
        QTest::qWait(40);
        QTest::mouseMove(window, up);
        QTest::qWait(80);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, up);
        QTest::qWait(120);
    }
    QVERIFY2(!exc.hiDriveInherit(),
             qPrintable(QStringLiteral("hiDrive drag did not set an override (hi %1 shared %2)")
                            .arg(exc.hiDrive()).arg(exc.driveDb())));
    {
        const QPointF p = hiDriveKnob->mapToScene(QPointF(hiDriveKnob->width() / 2, 40));
        QTest::mouseDClick(window, Qt::LeftButton, Qt::NoModifier, p.toPoint());
        QTest::qWait(150);
    }
    QVERIFY2(exc.hiDriveInherit(), "double-click did not reset hi drive to inherit");
    QVERIFY(qAbs(exc.hiDrive() - exc.driveDb()) < 1e-3);

    // toggling the button closes the popup again
    clickItem(window, modelButton);
    QTest::qWait(120);
    QVERIFY(!bandsOpt2->isVisible());
}

void QmlWiringTests::footerStatusVisible()
{
    QTemporaryDir tmp;
    setEnv(tmp);
    ExcModel exc;
    exc.setRawPreset(factoryPreset());

    Theme theme(QStringLiteral("/nonexistent"));
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("exc"), &exc);
    engine.load(QUrl::fromLocalFile(QStringLiteral(HURUEXCITER_SOURCE_DIR "/src/gui/Main.qml")));
    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml failed to load");
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    QVERIFY(window);
    /* Narrow tiled window: the footer used to overflow and clip the whole
     * status message (so chain/playback errors were invisible). */
    window->resize(941, 1021);
    window->show();
    QTest::qWait(300);

    QQuickItem *root = window->contentItem();
    QQuickItem *status = findByName(root, QStringLiteral("statusText"));
    QVERIFY2(status, "statusText not found");
    QVERIFY(status->isVisible());
    QVERIFY(status->width() >= 99.0);
    QVERIFY2(status->mapToScene(QPointF(status->width(), 0)).x() <= window->width() + 0.5,
             qPrintable(QStringLiteral("status right edge %1 > window %2")
                            .arg(status->mapToScene(QPointF(status->width(), 0)).x())
                            .arg(window->width())));
    QVERIFY(!status->property("text").toString().isEmpty());
}

void QmlWiringTests::demoMetersFollowSelection()
{
    QTemporaryDir tmp;
    setEnv(tmp);
    ExcModel exc;
    HxPreset p = factoryPreset();
    p.meter = HX_METER_IN;
    exc.setRawPreset(p);
    // demoSeed() loads presets/vintage.exc through hx_preset_path(), whose
    // first lookup is the cwd-relative "presets/<name>.exc": pin the cwd to
    // the source tree so the test does not depend on where it was launched
    // from (ctest runs it in build/, a bare run from the repo root found
    // vintage and flipped the meter to OUT).
    QDir::setCurrent(QStringLiteral(HURUEXCITER_SOURCE_DIR));
    exc.demoSeed();
    // re-assert the selection the test drives: demoSeed may have replaced
    // the preset with the vintage file's (meter = out)
    exc.setRawPreset(p);

    Theme theme(QStringLiteral("/nonexistent"));
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("exc"), &exc);
    engine.load(QUrl::fromLocalFile(QStringLiteral(HURUEXCITER_SOURCE_DIR "/src/gui/Main.qml")));
    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml failed to load");
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    QVERIFY(window);
    window->resize(1080, 760);
    window->show();
    QTest::qWait(300);

    QQuickItem *root = window->contentItem();
    QQuickItem *vuL = findByName(root, QStringLiteral("vuMeterL"));
    QQuickItem *vuR = findByName(root, QStringLiteral("vuMeterR"));
    QVERIFY(vuL && vuR);
    QVERIFY(qAbs(vuL->property("levelDb").toDouble() - exc.meterL()) < 0.01);
    QVERIFY(qAbs(vuR->property("levelDb").toDouble() - exc.meterR()) < 0.01);
    QCOMPARE(exc.meterMode(), (int)HX_METER_IN);
    const double inL = vuL->property("levelDb").toDouble();

    clickItem(window, findByName(root, QStringLiteral("meterSelectorOption2")));
    QCOMPARE(exc.meterMode(), (int)HX_METER_AX);
    QTest::qWait(100);
    QVERIFY(qAbs(vuL->property("levelDb").toDouble() - exc.meterL()) < 0.01);
    QVERIFY(qAbs(vuL->property("levelDb").toDouble() - inL) > 5.0);
    // changing the meter source in the preset also updates both meters
    QVERIFY(!vuL->property("clipped").toBool());
}

void QmlWiringTests::devicePickersFollowModel()
{
    QTemporaryDir tmp;
    setEnv(tmp);
    const QByteArray oldPath = qgetenv("PATH");
    const QString bin = tmp.path() + "/bin";
    QVERIFY(QDir().mkpath(bin));
    QFile s(bin + "/huruexciter-ctl");
    QVERIFY(s.open(QIODevice::WriteOnly));
    s.write("#!/bin/sh\n"
            "case \"$1\" in\n"
            "  sources) printf 'alsa_input.pci.hw-mic\\tBuilt-in Microphone\\n"
            "alsa_output.pci.hw-speakers.monitor\\tMonitor of Built-in Speakers\\n' ;;\n"
            "  sinks) printf 'dryrun.sink\\tDry-run Sink\\n' ;;\n"
            "  status) echo 'conf:     (none)'; echo 'target:   dryrun.sink' ;;\n"
            "esac\n");
    s.close();
    s.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    qputenv("PATH", (bin + ":" + QString::fromLocal8Bit(oldPath)).toUtf8());

    ExcModel exc;
    QTRY_VERIFY_WITH_TIMEOUT(exc.inputLabels().size() >= 3, 4000);
    QTRY_VERIFY_WITH_TIMEOUT(exc.inputIndex() == 0, 4000);

    Theme theme(QStringLiteral("/nonexistent"));
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("exc"), &exc);
    engine.load(QUrl::fromLocalFile(QStringLiteral(HURUEXCITER_SOURCE_DIR "/src/gui/Main.qml")));
    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml failed to load");
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    QVERIFY(window);
    window->resize(1080, 760);
    window->show();
    QTest::qWait(400);

    QQuickItem *root = window->contentItem();
    QQuickItem *inPicker = findByName(root, QStringLiteral("inputPicker"));
    QQuickItem *outPicker = findByName(root, QStringLiteral("outputPicker"));
    QVERIFY2(inPicker && outPicker, "device pickers not found");
    QCOMPARE(inPicker->property("count").toInt(), exc.inputLabels().size());
    QCOMPARE(outPicker->property("count").toInt(), exc.outputLabels().size());
    QCOMPARE(inPicker->property("currentIndex").toInt(), exc.inputIndex());
    QCOMPARE(outPicker->property("currentIndex").toInt(), exc.outputIndex());
    QVERIFY2(outPicker->property("count").toInt() > 0, "output picker empty");

    QQmlExpression assign(engine.rootContext(), inPicker, QStringLiteral("currentIndex = 2"));
    assign.evaluate();
    QCOMPARE(inPicker->property("currentIndex").toInt(), 2);
    exc.refreshDevices();
    QTRY_COMPARE_WITH_TIMEOUT(inPicker->property("currentIndex").toInt(), exc.inputIndex(), 4000);

    qputenv("PATH", oldPath);
}

void QmlWiringTests::rackedLocksPickers()
{
    QTemporaryDir tmp;
    setEnv(tmp);
    const QByteArray oldPath = qgetenv("PATH");
    const QString bin = tmp.path() + "/bin";
    QVERIFY(QDir().mkpath(bin));
    auto writeStub = [&bin](const QString &name, const QString &body) {
        QFile f(bin + "/" + name);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(body.toLatin1());
        f.close();
        QVERIFY(QFile::setPermissions(bin + "/" + name,
                                      QFileInfo(bin + "/" + name).permissions()
                                          | QFileDevice::ExeOwner));
    };
    writeStub(QStringLiteral("hururack"),
              "#!/bin/sh\nif [ \"$1\" = --slot-of ]; then echo 0; exit 0; fi\nexit 1\n");
    writeStub(QStringLiteral("hururack-ctl"),
              "#!/bin/sh\ncase \"$1\" in\n"
              "  status) printf 'conf: /tmp/90-hururack-sink.conf\\ntarget: dryrun.sink\\ninput: system\\nbypassed: no\\n' ;;\n"
              "  sources|sinks) exit 0 ;;\n"
              "esac\n");
    writeStub(QStringLiteral("huruexciter-ctl"),
              "#!/bin/sh\ncase \"$1\" in\n"
              "  sources) printf 'alsa_input.pci.hw-mic\\tBuilt-in Microphone\\n' ;;\n"
              "  sinks) printf 'dryrun.sink\\tDry-run Sink\\n' ;;\n"
              "  status) printf 'conf: (none)\\ntarget: dryrun.sink\\ninput: system\\nbypassed: no\\n' ;;\n"
              "esac\n");
    qputenv("PATH", (bin + ":" + QString::fromLocal8Bit(oldPath)).toUtf8());

    ExcModel exc;
    Theme theme(QStringLiteral("/nonexistent"));
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("exc"), &exc);
    engine.load(QUrl::fromLocalFile(QStringLiteral(HURUEXCITER_SOURCE_DIR "/src/gui/Main.qml")));
    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml failed to load");
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    QVERIFY(window);
    window->resize(1080, 760);
    window->show();

    QQuickItem *inPicker = findByName(window->contentItem(), QStringLiteral("inputPicker"));
    QQuickItem *outPicker = findByName(window->contentItem(), QStringLiteral("outputPicker"));
    QQuickItem *refresh = findByName(window->contentItem(), QStringLiteral("devicesRefresh"));
    QQuickItem *hint = findByName(window->contentItem(), QStringLiteral("rackHint"));
    QVERIFY2(inPicker && outPicker && refresh && hint, "picker row not found");

    QTRY_VERIFY_WITH_TIMEOUT(exc.racked(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!inPicker->property("enabled").toBool(), 3000);
    QVERIFY(!outPicker->property("enabled").toBool());
    QVERIFY(!refresh->property("enabled").toBool());
    QVERIFY(qAbs(inPicker->property("opacity").toDouble() - 0.45) < 0.01);
    QVERIFY(hint->property("visible").toBool());
    QVERIFY2(hint->property("text").toString().contains(QStringLiteral("slot 1")),
             qPrintable(hint->property("text").toString()));
    QVERIFY2(hint->property("text").toString().contains(QStringLiteral("hururack")),
             qPrintable(hint->property("text").toString()));

    writeStub(QStringLiteral("hururack"), "#!/bin/sh\nexit 1\n");
    QTRY_VERIFY_WITH_TIMEOUT(!exc.racked(), 6000);
    QTRY_VERIFY_WITH_TIMEOUT(inPicker->property("enabled").toBool(), 3000);
    QVERIFY(outPicker->property("enabled").toBool());
    QVERIFY(refresh->property("enabled").toBool());
    QVERIFY(!hint->property("visible").toBool());

    qputenv("PATH", oldPath);
}

QTEST_MAIN(QmlWiringTests)
#include "qml_wiring_tests.moc"
