// huruexciter-gui — the aural exciter window.
//
//   huruexciter-gui                     the window (raises the running one)
//   huruexciter-gui --source FILE       start with FILE loaded (paused)
//   huruexciter-gui --source FILE --play   start playing it
//   huruexciter-gui --shot FILE         render the window offscreen to FILE and exit
//   huruexciter-gui --demo              (with --shot) seed a preset + synthetic meter levels
//   huruexciter-gui --status            one line of state
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>

#include <cmath>
#include <csignal>
#include <unistd.h>

#include "excmodel.h"
#include "theme.h"

namespace {

struct Options {
    QString shotPath;
    QString source;
    bool demo = false;
    bool play = false;
    bool status = false;
    bool help = false;
    bool version = false;
    bool unknown = false;
};

Options parseOptions(int argc, char *argv[])
{
    Options o;
    for (int i = 1; i < argc; ++i) {
        const QString a = QString::fromLocal8Bit(argv[i]);
        if (a == QLatin1String("--shot") && i + 1 < argc) o.shotPath = QString::fromLocal8Bit(argv[++i]);
        else if (a == QLatin1String("--source") && i + 1 < argc) o.source = QString::fromLocal8Bit(argv[++i]);
        else if (a == QLatin1String("--demo")) o.demo = true;
        else if (a == QLatin1String("--play")) o.play = true;
        else if (a == QLatin1String("--status")) o.status = true;
        else if (a == QLatin1String("--help") || a == QLatin1String("-h")) o.help = true;
        else if (a == QLatin1String("--version")) o.version = true;
        else o.unknown = true;
    }
    return o;
}

void printUsage()
{
    QTextStream out(stdout);
    out << "Usage: huruexciter-gui [options]\n\n"
           "  (no options)               the window\n"
           "  --source FILE              load FILE as the audio source\n"
           "  --play                     start playback\n"
           "  --status                   one line: mode, preset, engine state\n"
           "  --shot FILE                render the window offscreen to FILE and exit\n"
           "  --demo                     (with --shot) seed bands + synthetic spectrum\n"
           "  --help, --version\n";
    out.flush();
}

QString instanceSocketPath()
{
    const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (runtime.isEmpty()) return {};
    return runtime + QStringLiteral("/huruexciter-gui-%1.sock").arg(QString::number(::getuid()));
}

bool raiseRunningInstance(const QString &path)
{
    QLocalSocket socket;
    socket.connectToServer(path);
    if (!socket.waitForConnected(300)) return false;
    socket.write("raise\n");
    socket.flush();
    socket.waitForBytesWritten(300);
    socket.disconnectFromServer();
    return true;
}

bool presetMatches(const HxPreset &a, const HxPreset &b)
{
    const auto close = [](float x, float y) { return std::fabs((double)x - (double)y) <= 1e-3; };
    return a.mode == b.mode && a.meter == b.meter && a.mains_hz == b.mains_hz &&
           a.oversample == b.oversample && a.stereo == b.stereo &&
           close(a.input_db, b.input_db) && close(a.ax_mix, b.ax_mix) &&
           close(a.output_db, b.output_db) && close(a.noise, b.noise) &&
           close(a.hp_hz, b.hp_hz) && close(a.drive_db, b.drive_db) &&
           close(a.bias, b.bias) && close(a.thresh_db, b.thresh_db) &&
           close(a.phase_hz, b.phase_hz) && close(a.bb, b.bb) &&
           close(a.bb_freq, b.bb_freq) && a.bands == b.bands &&
           close(a.split_hz, b.split_hz) && close(a.split2_hz, b.split2_hz) &&
           close(a.hi_mix, b.hi_mix) && close(a.mid_mix, b.mid_mix) &&
           a.linear_phase == b.linear_phase &&
           close(a.lo_drive, b.lo_drive) && close(a.hi_drive, b.hi_drive) &&
           close(a.mid_drive, b.mid_drive) &&
           close(a.lo_thresh, b.lo_thresh) && close(a.hi_thresh, b.hi_thresh) &&
           close(a.mid_thresh, b.mid_thresh);
}

QString presetNameFor(const HxPreset &p)
{
    QStringList dirs;
    dirs << QStringLiteral(HURUEXCITER_SOURCE_DIR "/presets");
    QString base = qEnvironmentVariable("XDG_CONFIG_HOME");
    if (base.isEmpty()) base = QDir::homePath() + QStringLiteral("/.config");
    dirs << base + QStringLiteral("/huruexciter/presets");
    for (const QString &d : dirs) {
        const QFileInfoList files =
            QDir(d).entryInfoList(QStringList{QStringLiteral("*.exc")}, QDir::Files);
        for (const QFileInfo &fi : files) {
            HxPreset q;
            char err[128];
            if (hx_preset_parse_file(fi.absoluteFilePath().toLocal8Bit().constData(),
                                     &q, err, sizeof(err)) == 0 &&
                presetMatches(p, q))
                return fi.completeBaseName();
        }
    }
    return {};
}

}  // namespace

int main(int argc, char *argv[])
{
    /* A dead child reader (paplay/ffmpeg) must never terminate the window
     * with SIGPIPE; writes fail with EPIPE and the engine reports normally. */
    std::signal(SIGPIPE, SIG_IGN);
    const Options options = parseOptions(argc, argv);
    if (options.help || options.unknown) {
        QCoreApplication app(argc, argv);
        if (options.unknown) QTextStream(stderr) << "huruexciter-gui: unknown argument\n";
        QTextStream(stderr).flush();
        printUsage();
        return options.unknown ? 2 : 0;
    }
    if (options.version) {
        QCoreApplication app(argc, argv);
        QTextStream(stdout) << "huruexciter-gui " << HURUEXCITER_GUI_VERSION << '\n';
        return 0;
    }
    if (options.status) {
        QCoreApplication app(argc, argv);
        char path[512] = {0};
        QString sharedPath;
        HxPreset p;
        hx_preset_default(&p);
        bool live = false;
        int running = 0;
        if (hx_shared_default_path(path, sizeof(path)) == 0) {
            sharedPath = QString::fromLocal8Bit(path);
            if (::access(path, R_OK) == 0) {
                /* Read-only: `--status` must never create or overwrite the
                 * live shared preset (constructing ExcModel used to write
                 * the startup preset over a running chain's settings). */
                HxShared *sh = hx_shared_open(path, 0);
                if (sh) {
                    HxPreset got;
                    if (hx_shared_read_params(sh, &got)) {
                        p = got;
                        running = sh->running;
                        live = true;
                    }
                    hx_shared_close(sh);
                }
            }
        }
        QString name;
        if (live) {
            name = presetNameFor(p);
        } else {
            /* Nothing live yet: report what the window would start with. */
            char presetPath[600];
            if (hx_preset_path("vocal", presetPath, sizeof(presetPath)) == 0) {
                HxPreset vp;
                char err[128];
                if (hx_preset_parse_file(presetPath, &vp, err, sizeof(err)) == 0) {
                    p = vp;
                    name = QStringLiteral("vocal");
                }
            }
            if (name.isEmpty()) name = presetNameFor(p);
        }
        QTextStream out(stdout);
        out << "mode " << hx_mode_name(p.mode)
            << " · preset " << (name.isEmpty() ? QStringLiteral("custom") : name)
            << " · engine " << (running ? "live" : "idle")
            << " · shared " << sharedPath << '\n';
        out.flush();
        return 0;
    }

    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("huruexciter-gui"));
    QGuiApplication::setApplicationVersion(QStringLiteral(HURUEXCITER_GUI_VERSION));
    app.setDesktopFileName(QStringLiteral("huruexciter-gui"));

    const QString socketPath = instanceSocketPath();
    QLocalServer server;
    if (options.shotPath.isEmpty() && !socketPath.isEmpty()) {
        if (server.listen(socketPath)) {
            QObject::connect(&server, &QLocalServer::newConnection, &app, [&server, &app]() {
                while (QLocalSocket *socket = server.nextPendingConnection()) {
                    QObject::connect(socket, &QLocalSocket::disconnected, socket, &QLocalSocket::deleteLater);
                    QObject::connect(socket, &QLocalSocket::readyRead, socket, [&app, socket]() {
                        socket->readAll();
                        socket->disconnectFromServer();
                        for (QObject *root : app.topLevelWindows()) {
                            if (auto *w = qobject_cast<QQuickWindow *>(root)) {
                                w->show(); w->raise(); w->requestActivate();
                            }
                        }
                    });
                }
            });
        } else if (raiseRunningInstance(socketPath)) {
            return 0;
        } else {
            QLocalServer::removeServer(socketPath);
            server.listen(socketPath);
        }
    }

    Theme theme;
    ExcModel exc;
    if (!options.source.isEmpty()) exc.setSourceFile(options.source);
    if (options.demo) exc.demoSeed();

    QQmlApplicationEngine engine;
    QObject::connect(&engine, &QQmlApplicationEngine::warnings, &app,
                     [](const QList<QQmlError> &warnings) {
                         for (const QQmlError &w : warnings)
                             QTextStream(stderr) << "qml: " << w.toString() << '\n';
                     });
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("exc"), &exc);
    engine.loadFromModule("HuruExciter", "Main");
    if (engine.rootObjects().isEmpty()) {
        QTextStream(stderr) << "error: the window failed to load (see the QML errors above)\n";
        return 1;
    }

    if (options.play && options.shotPath.isEmpty()) {
        QTimer::singleShot(200, &app, [&exc]() { exc.play(); });
    }

    if (!options.shotPath.isEmpty()) {
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
        window->setVisible(true);
        QTimer::singleShot(1400, &app, [window, shot = options.shotPath]() {
            const bool saved = window->grabWindow().save(shot);
            QTextStream(stderr) << (saved ? "saved " : "could not save ") << shot << '\n';
            QGuiApplication::quit();
        });
    }
    return app.exec();
}
