#include "controls.h"

#include <QDBusConnection>
#include <QDir>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QDateTime>
#include <QLocale>
#include <QSaveFile>
#include <QStandardPaths>

#include <pwd.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace {
const auto pkexec = u"/usr/bin/pkexec"_s;
const auto properties = u"org.freedesktop.DBus.Properties"_s;
const auto powerService = u"org.freedesktop.UPower.PowerProfiles"_s;
const auto powerPath = u"/org/freedesktop/UPower/PowerProfiles"_s;
const auto kwin = u"org.kde.KWin"_s;

QString helper(const QString &name)
{
    return QString::fromUtf8(LPT_HELPERS) + u"/"_s + name;
}

QString resultError(QProcess &process, int code, const QString &fallback)
{
    if (code == 126) {
        return QObject::tr("Administrator approval was canceled.");
    }
    if (code == 127) {
        return QObject::tr("System access could not be authorized. Use an active local KDE session.");
    }
    const auto message = QString::fromUtf8(process.readAllStandardError()).trimmed();
    return message.isEmpty() ? fallback : message.left(500);
}
} // namespace

SystemAccess::SystemAccess(QObject *parent) : QObject(parent)
{
    connect(&process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        if (code != 0 || status != QProcess::NormalExit || !authorized()) {
            errorMessage = resultError(process, code, tr("Could not set up system access."));
        }
        emit changed();
    });
    connect(&process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            errorMessage = tr("Could not start administrator authorization.");
            emit changed();
        }
    });
}

bool SystemAccess::installed()
{
    return QFileInfo(pkexec).isExecutable() && QFileInfo(helper(u"access"_s)).isExecutable()
        && QFileInfo(QString::fromUtf8(LPT_POLICY)).isFile();
}

bool SystemAccess::authorized()
{
    const uid_t uid = getuid();
    const auto *account = getpwuid(uid);
    QFile grant(QString::fromUtf8(LPT_GRANTS) + u"/"_s + QString::number(uid));
    return account && QFileInfo(grant).ownerId() == 0 && grant.open(QIODevice::ReadOnly)
        && grant.read(512).trimmed() == QByteArray(account->pw_name);
}

bool SystemAccess::busy() const { return process.state() != QProcess::NotRunning; }

void SystemAccess::authorize()
{
    if (!busy() && !authorized() && installed()) {
        errorMessage.clear();
        process.start(pkexec, {helper(u"access"_s), u"authorize"_s});
        emit changed();
    }
}

PowerProfiles::PowerProfiles(QObject *parent)
    : QObject(parent), service(powerService, QDBusConnection::systemBus(),
                               QDBusServiceWatcher::WatchForOwnerChange)
{
    QDBusConnection::systemBus().connect(powerService, powerPath, properties, u"PropertiesChanged"_s,
        this, SLOT(profilesChanged(QString,QVariantMap,QStringList)));
    connect(&service, &QDBusServiceWatcher::serviceOwnerChanged, this, &PowerProfiles::refresh);
    connect(&sensorReader, &Sensors::readingChanged, this, &PowerProfiles::changed);
    // Turbo Boost and the Dell thermal mode have no change signal, and another
    // app (Topivo, BIOS hotkeys) can change them, so read them back now and then.
    poll.setInterval(15000);
    connect(&poll, &QTimer::timeout, this, &PowerProfiles::refresh);
    poll.start();
    connect(&process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        finished(status == QProcess::NormalExit ? code : -1);
    });
    connect(&process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            errorMessage = tr("Install the Linux Power Toys RPM to use Power.");
            complete(false);
        }
    });
}

QStringList PowerProfiles::modes()
{
    return {u"power-saver"_s, u"cool"_s, u"balanced"_s, u"gaming"_s};
}

QString PowerProfiles::label(const QString &profile)
{
    if (profile == u"power-saver"_s) return tr("Power Saver");
    if (profile == u"cool"_s) return tr("Cool");
    if (profile == u"balanced"_s) return tr("Balanced");
    if (profile == u"performance"_s) return tr("Performance");
    if (profile == u"gaming"_s) return tr("Gaming");
    return tr("Unavailable");
}

QStringList PowerProfiles::available() const
{
    QStringList result;
    for (const auto &entry : status.value(u"available"_s).toArray()) {
        result.append(entry.toString());
    }
    return result;
}

QString PowerProfiles::current() const { return status.value(u"mode"_s).toString(); }
QString PowerProfiles::systemProfile() const { return status.value(u"profile"_s).toString(); }
bool PowerProfiles::managed() const { return status.value(u"managed"_s).toBool(); }
bool PowerProfiles::busy() const { return !operation.isEmpty(); }
bool PowerProfiles::applying() const { return busy() && operation != u"status"_s; }

bool PowerProfiles::needsAccess(const QString &) const
{
    // Every mode sets Turbo Boost and the Dell thermal mode where the computer has them.
    return managed();
}

QString PowerProfiles::details() const
{
    if (systemProfile().isEmpty()) {
        return busy() ? tr("Reading system power profiles…") : tr("No power profiles are available.");
    }
    const auto turbo = status.value(u"turbo"_s).toString();
    const auto thermal = status.value(u"thermal"_s).toString();
    QStringList lines;
    if (current().isEmpty() && managed()) {
        lines.append(tr("Turbo Boost or the Dell mode was changed outside Linux Power Toys. Pick a mode to set them again."));
    }
    if (!turbo.isEmpty()) lines.append(tr("Turbo Boost  %1").arg(turbo == u"0"_s ? tr("On") : tr("Off")));
    if (!thermal.isEmpty()) lines.append(tr("Dell thermal mode  %1").arg(thermal));
    lines.append(sensorReader.lines());
    return lines.join(u'\n');
}

void PowerProfiles::profilesChanged(const QString &interface, const QVariantMap &changes,
                                    const QStringList &invalidated)
{
    if (interface != powerService) {
        return;
    }
    for (const auto &key : {u"ActiveProfile"_s, u"Profiles"_s}) {
        if (changes.contains(key) || invalidated.contains(key)) {
            refresh();
            return;
        }
    }
}

void PowerProfiles::refresh()
{
    if (busy()) {
        pendingRefresh = true;
    } else {
        run();
    }
}

void PowerProfiles::select(const QString &profile)
{
    if (busy() || !available().contains(profile) || profile == current()) {
        return;
    }
    if (needsAccess(profile) && (!SystemAccess::authorized() || !SystemAccess::installed())) {
        errorMessage = tr("Set up system access to change power modes.");
        emit changed();
        return;
    }
    errorMessage.clear();
    run(profile);
}

void PowerProfiles::run(const QString &profile)
{
    operation = profile.isEmpty() ? u"status"_s : profile;
    QStringList args = profile.isEmpty() ? QStringList{u"status"_s}
                                        : QStringList{u"apply"_s, profile};
    const auto executable = helper(u"power"_s);
    if (!profile.isEmpty() && needsAccess(profile)) {
        args.prepend(executable);
        process.start(pkexec, args);
    } else {
        process.start(executable, args);
    }
    emit changed();
}

void PowerProfiles::finished(int code)
{
    const auto result = QJsonDocument::fromJson(process.readAllStandardOutput());
    const bool success = code == 0 && result.isObject();
    if (success) {
        status = result.object();
    } else if (operation != u"status"_s || errorMessage.isEmpty()) {
        errorMessage = resultError(process, code, tr("Could not read or change the system power profile."));
    }
    complete(success);
}

void PowerProfiles::complete(bool success)
{
    const bool applying = operation != u"status"_s;
    operation.clear();
    emit changed();
    if (applying) emit applied(success);
    if (pendingRefresh || (applying && !success)) {
        pendingRefresh = false;
        QTimer::singleShot(0, this, [this] { if (!busy()) refresh(); });
    }
}

namespace {
const auto cleanerUnit = u"linux-power-toys-cleaner"_s;

QString unitDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + u"/systemd/user"_s;
}

QString unitFile(const QString &suffix)
{
    return unitDir() + u"/"_s + cleanerUnit + suffix;
}

bool writeFile(const QString &path, const QString &text)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
    file.write(text.toUtf8());
    return file.commit();
}

int systemctl(const QStringList &args)
{
    QProcess process;
    process.setStandardOutputFile(QProcess::nullDevice());
    process.setStandardErrorFile(QProcess::nullDevice());
    process.start(u"systemctl"_s, QStringList{u"--user"_s} + args);
    if (!process.waitForFinished(10000)) return -1;
    return process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
}

QString humanSize(qint64 bytes)
{
    return QLocale().formattedDataSize(bytes, 1, QLocale::DataSizeSIFormat);
}

QString countText(const QJsonObject &result)
{
    return QObject::tr("%1 files · %2").arg(QLocale().toString(result.value(u"files"_s).toInteger()),
                                            humanSize(result.value(u"bytes"_s).toInteger()));
}
} // namespace

Cleaner::Cleaner(QObject *parent) : QObject(parent)
{
    connect(&process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        const auto output = QString::fromUtf8(process.readAllStandardOutput()).trimmed();
        const auto result = QJsonDocument::fromJson(output.section(u'\n', -1).toUtf8()).object();
        if (status != QProcess::NormalExit || (code != 0 && result.isEmpty())) {
            errorMessage = resultError(process, code, tr("BleachBit did not finish."));
        } else if (!result.value(u"ok"_s).toBool(true)) {
            errorMessage = result.value(u"error"_s).toString();
        } else if (running == u"preview"_s) {
            previewText = tr("The options ticked in BleachBit would remove about %1. "
                             "Apps that are open when a clean starts are skipped.").arg(countText(result));
        }
        running.clear();
        emit changed();
    });
    connect(&process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            errorMessage = tr("Could not start the cleaner helper.");
            running.clear();
            emit changed();
        }
    });
}

bool Cleaner::available()
{
    return !QStandardPaths::findExecutable(u"bleachbit"_s).isEmpty()
        && QFileInfo(helper(u"cleaner"_s)).isExecutable();
}

bool Cleaner::scheduled()
{
    return QFileInfo::exists(unitDir() + u"/graphical-session-pre.target.wants/"_s + cleanerUnit + u".service"_s);
}

bool Cleaner::dailyTimer()
{
    return QFileInfo::exists(unitDir() + u"/timers.target.wants/"_s + cleanerUnit + u".timer"_s);
}

QString Cleaner::schedule(bool atLogin, bool daily)
{
    const auto service = cleanerUnit + u".service"_s;
    const auto timer = cleanerUnit + u".timer"_s;
    if (!atLogin) {
        systemctl({u"disable"_s, u"--now"_s, timer});
        systemctl({u"disable"_s, service});
        QFile::remove(unitFile(u".timer"_s));
        QFile::remove(unitFile(u".service"_s));
        systemctl({u"daemon-reload"_s});
        return scheduled() || dailyTimer() ? tr("Could not turn off the scheduled clean.") : QString();
    }
    QDir().mkpath(unitDir());
    // Ordered before graphical-session-pre.target: on the first login of a day
    // the clean finishes before Plasma starts and before autostart apps open.
    const auto unit = uR"([Unit]
Description=Linux Power Toys Cleaner: run BleachBit once per day before desktop apps start
Before=graphical-session-pre.target

[Service]
Type=oneshot
ExecStart="%1" run
TimeoutStartSec=15min
Nice=10
IOSchedulingClass=idle

[Install]
WantedBy=graphical-session-pre.target
)"_s.arg(helper(u"cleaner"_s));
    const auto timerUnit = uR"([Unit]
Description=Linux Power Toys Cleaner on days the computer is not restarted

[Timer]
OnCalendar=*-*-* 05:00
Unit=%1

[Install]
WantedBy=timers.target
)"_s.arg(service);
    if (!writeFile(unitFile(u".service"_s), unit)) return tr("Could not write the cleaner schedule.");
    if (daily && !writeFile(unitFile(u".timer"_s), timerUnit)) return tr("Could not write the cleaner schedule.");
    systemctl({u"daemon-reload"_s});
    if (systemctl({u"enable"_s, service}) != 0) return tr("Could not turn on the scheduled clean.");
    if (daily) {
        if (systemctl({u"enable"_s, u"--now"_s, timer}) != 0) return tr("Could not turn on the 05:00 clean.");
    } else {
        systemctl({u"disable"_s, u"--now"_s, timer});
        QFile::remove(unitFile(u".timer"_s));
        systemctl({u"daemon-reload"_s});
    }
    return {};
}

bool Cleaner::busy() const
{
    return !running.isEmpty();
}

QString Cleaner::lastResult() const
{
    const auto base = QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation);
    QFile file(base + u"/linux-power-toys/cleaner.json"_s);
    if (!file.open(QIODevice::ReadOnly)) return tr("No clean has run yet.");
    const auto last = QJsonDocument::fromJson(file.readAll()).object().value(u"last"_s).toObject();
    const auto when = QDateTime::fromString(last.value(u"at"_s).toString(), Qt::ISODate);
    if (!when.isValid()) return tr("No clean has run yet.");
    const auto at = QLocale().toString(when.toLocalTime(), u"ddd d MMM, HH:mm"_s);
    if (!last.value(u"ok"_s).toBool()) {
        return tr("Last clean %1 failed: %2").arg(at, last.value(u"error"_s).toString());
    }
    QString text = tr("Last clean %1: %2 removed.").arg(at, countText(last));
    QStringList skipped;
    for (const auto &name : last.value(u"skipped"_s).toArray()) skipped << name.toString();
    if (!skipped.isEmpty()) text += u" "_s + tr("Skipped while open: %1.").arg(skipped.join(u", "_s));
    return text;
}

void Cleaner::preview()
{
    start(u"preview"_s);
}

void Cleaner::cleanNow()
{
    start(u"now"_s);
}

void Cleaner::start(const QString &mode)
{
    if (busy()) return;
    errorMessage.clear();
    running = mode;
    process.start(helper(u"cleaner"_s), {mode});
    emit changed();
}

TouchpadEdges::TouchpadEdges(QObject *parent)
    : QObject(parent), compositor(kwin, QDBusConnection::sessionBus(),
                                  QDBusServiceWatcher::WatchForUnregistration)
{
    process.setReadChannel(QProcess::StandardOutput);
    retry.setSingleShot(true);
    retry.setInterval(100);
    connect(&retry, &QTimer::timeout, this, &TouchpadEdges::confirmDevice);
    connect(&compositor, &QDBusServiceWatcher::serviceUnregistered, this, [this] {
        errorMessage = tr("KWin stopped. Enable Touchpad Edges again to reconnect.");
        stop();
    });
    connect(&process, &QProcess::readyReadStandardOutput, this, &TouchpadEdges::messages);
    connect(&process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        finished(status == QProcess::NormalExit ? code : -1);
    });
    connect(&process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) finished(-1);
    });
}

TouchpadEdges::~TouchpadEdges()
{
    // The owner is being torn down; its slots must not run from here.
    disconnect(this, nullptr, nullptr, nullptr);
    process.disconnect(this);
    process.closeWriteChannel();
    if (running()) process.waitForFinished(700);
}

QString TouchpadEdges::unavailableReason()
{
    if (!QGuiApplication::platformName().startsWith(u"wayland"_s)) {
        return tr("Touchpad Edges requires a local KDE Plasma Wayland session.");
    }
    if (!QFileInfo(helper(u"touchpad"_s)).isExecutable() || !SystemAccess::installed()) {
        return tr("Install the Linux Power Toys RPM to use Touchpad Edges.");
    }
    return {};
}

bool TouchpadEdges::running() const { return process.state() != QProcess::NotRunning; }

void TouchpadEdges::start()
{
    if (running()) return;
    device.clear();
    errorMessage = unavailableReason();
    const auto bus = QDBusConnection::sessionBus().interface();
    if (errorMessage.isEmpty() && (!bus || !bus->isServiceRegistered(kwin).value())) {
        errorMessage = tr("KWin is unavailable. Enable Touchpad Edges again after KDE starts.");
    }
    if (errorMessage.isEmpty() && !SystemAccess::authorized()) {
        errorMessage = tr("Set up system access to enable Touchpad Edges.");
    }
    if (errorMessage.isEmpty()) {
        stopping = false;
        process.start(pkexec, {helper(u"touchpad"_s), u"start"_s});
    }
    emit changed();
}

void TouchpadEdges::stop()
{
    stopping = true;
    ready = false;
    retry.stop();
    process.closeWriteChannel();
    emit changed();
}

void TouchpadEdges::messages()
{
    static const QRegularExpression eventName(u"^DEVICE (event[0-9]+)$"_s);
    while (process.canReadLine()) {
        const auto line = QString::fromUtf8(process.readLine()).trimmed();
        if (stopping) continue;
        const auto match = eventName.match(line);
        if (match.hasMatch() && device.isEmpty()) {
            device = match.captured(1);
            attempts = 40;
            confirmDevice();
        } else if (line == u"ON"_s) {
            ready = true;
            emit changed();
        } else if (ready) {
            shortcut(line);
        }
    }
}

void TouchpadEdges::confirmDevice()
{
    auto call = QDBusMessage::createMethodCall(kwin, u"/org/kde/KWin/InputDevice/"_s + device,
                                               properties, u"GetAll"_s);
    call.setAutoStartService(false);
    call << u"org.kde.KWin.InputDevice"_s;
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(call, 150), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher] {
        const QDBusPendingReply<QVariantMap> reply(*watcher);
        watcher->deleteLater();
        if (stopping || !running()) return;
        const auto props = reply.isValid() ? reply.value() : QVariantMap{};
        if (props.value(u"touchpad"_s).toBool() && props.value(u"enabled"_s).toBool()) {
            process.write("ready\n");
        } else if (--attempts > 0) {
            retry.start();
        }
    });
}

void TouchpadEdges::shortcut(const QString &action)
{
    QString component, name;
    if (action == u"volume+"_s || action == u"volume-"_s) {
        component = u"kmix"_s;
        name = action.endsWith(u'+') ? u"increase_volume_small"_s : u"decrease_volume_small"_s;
    } else if (action == u"brightness+"_s || action == u"brightness-"_s) {
        component = u"org_kde_powerdevil"_s;
        name = action.endsWith(u'+') ? u"Increase Screen Brightness Small"_s : u"Decrease Screen Brightness Small"_s;
    } else {
        return;
    }
    auto call = QDBusMessage::createMethodCall(u"org.kde.kglobalaccel"_s, u"/component/"_s + component,
                                              u"org.kde.kglobalaccel.Component"_s, u"invokeShortcut"_s);
    call.setAutoStartService(false);
    call << name;
    QDBusConnection::sessionBus().asyncCall(call, 800);
}

void TouchpadEdges::finished(int code)
{
    retry.stop();
    ready = false;
    if (!stopping) {
        errorMessage = resultError(process, code, tr("The touchpad relay stopped. Enable it again to reconnect."));
    }
    emit changed();
}

namespace {
QString readText(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromLatin1(file.readAll()).trimmed() : QString();
}

int readMilli(const QString &path)
{
    bool ok = false;
    const int value = path.isEmpty() ? 0 : readText(path).toInt(&ok);
    return ok ? qRound(value / 1000.0) : -1;
}

class SensorWorker final : public QObject {
    Q_OBJECT

public:
    SensorWorker()
    {
        QString vendorCpu, vendorGpu;
        QList<std::tuple<QString, QString, QString>> temps;
        const QDir hwmon(u"/sys/class/hwmon"_s);
        for (const auto &entry : hwmon.entryList({u"hwmon*"_s}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
            const QDir dir(hwmon.filePath(entry));
            const auto name = readText(dir.filePath(u"name"_s));
            for (const auto &input : dir.entryList({u"temp*_input"_s}, QDir::Files, QDir::Name)) {
                const auto path = dir.filePath(input);
                const auto label = readText(QString(path).replace(u"_input"_s, u"_label"_s)).toLower();
                temps.append({name, label, path});
                // Laptop firmware drivers label their own CPU and GPU sensors.
                if (label == u"cpu"_s && vendorCpu.isEmpty()) vendorCpu = path;
                if (label == u"gpu"_s && vendorGpu.isEmpty()) vendorGpu = path;
            }
            for (const auto &input : dir.entryList({u"fan*_input"_s}, QDir::Files, QDir::Name)) {
                fans.append(dir.filePath(input));
            }
        }
        const auto find = [&temps](std::initializer_list<std::pair<const char *, const char *>> wanted) {
            for (const auto &[name, label] : wanted) {
                for (const auto &[n, l, path] : temps) {
                    if (n == QLatin1String(name) && l.startsWith(QLatin1String(label))) return path;
                }
            }
            return QString();
        };
        cpu = find({{"coretemp", "package id 0"}, {"k10temp", "tctl"}, {"k10temp", "tdie"},
                    {"zenpower", "tdie"}, {"coretemp", ""}, {"k10temp", ""}});
        if (cpu.isEmpty()) cpu = vendorCpu;
        gpu = find({{"amdgpu", "edge"}, {"nouveau", ""}, {"radeon", ""}});
        if (gpu.isEmpty()) gpu = vendorGpu;
        const QDir policies(u"/sys/devices/system/cpu/cpufreq"_s);
        for (const auto &policy : policies.entryList({u"policy*"_s}, QDir::Dirs)) {
            freqs.append(policies.filePath(policy + u"/scaling_cur_freq"_s));
        }
        timer.setInterval(4000);
        connect(&timer, &QTimer::timeout, this, &SensorWorker::read);
    }

    bool found() const { return !cpu.isEmpty() || !fans.isEmpty(); }

    void start()
    {
        read();
        timer.start();
    }

    void read()
    {
        SensorReading result;
        result.cpuTemp = readMilli(cpu);
        result.gpuTemp = readMilli(gpu);
        for (const auto &path : std::as_const(fans)) {
            bool ok = false;
            const int rpm = readText(path).toInt(&ok);
            if (ok) result.fans.append(rpm);
        }
        qint64 total = 0;
        int count = 0;
        for (const auto &path : std::as_const(freqs)) {
            bool ok = false;
            const auto khz = readText(path).toLongLong(&ok);
            if (ok) {
                total += khz;
                ++count;
            }
        }
        if (count) result.cpuMHz = int(total / count / 1000);
        emit reading(result);
    }

signals:
    void reading(const SensorReading &result);

private:
    QString cpu;
    QString gpu;
    QStringList fans;
    QStringList freqs;
    QTimer timer{this}; // a child, so moveToThread() moves it with the worker
};
} // namespace

Sensors::Sensors(QObject *parent) : QObject(parent)
{
    qRegisterMetaType<SensorReading>();
    auto *sensors = new SensorWorker;
    hasSensors = sensors->found();
    worker = sensors;
    if (!hasSensors) {
        delete sensors;
        worker = nullptr;
        return;
    }
    sensors->moveToThread(&thread);
    connect(&thread, &QThread::finished, sensors, &QObject::deleteLater);
    connect(sensors, &SensorWorker::reading, this, [this](const SensorReading &result) {
        last = result;
        emit readingChanged();
    });
    thread.setObjectName(u"lpt-sensors"_s);
    thread.start(QThread::LowPriority);
    QMetaObject::invokeMethod(sensors, &SensorWorker::start, Qt::QueuedConnection);
}

Sensors::~Sensors()
{
    thread.quit();
    thread.wait();
}

QString Sensors::summary() const
{
    QStringList parts;
    if (last.cpuTemp >= 0) parts.append(tr("CPU %1 °C").arg(last.cpuTemp));
    if (last.gpuTemp >= 0) parts.append(tr("GPU %1 °C").arg(last.gpuTemp));
    if (!last.fans.isEmpty()) {
        QStringList rpm;
        for (const int value : last.fans) rpm.append(QString::number(value));
        parts.append(tr("Fans %1 RPM").arg(rpm.join(u" / "_s)));
    }
    return parts.join(u"  ·  "_s);
}

QStringList Sensors::lines() const
{
    QStringList result;
    if (last.cpuTemp >= 0) {
        result.append(last.cpuMHz > 0 ? tr("CPU  %1 °C at %2 GHz").arg(last.cpuTemp).arg(last.cpuMHz / 1000.0, 0, 'f', 1)
                                      : tr("CPU  %1 °C").arg(last.cpuTemp));
    }
    if (last.gpuTemp >= 0) result.append(tr("GPU  %1 °C").arg(last.gpuTemp));
    if (!last.fans.isEmpty()) {
        QStringList rpm;
        for (const int value : last.fans) rpm.append(QString::number(value));
        result.append(tr("Fans  %1 RPM").arg(rpm.join(u" / "_s)));
    }
    return result;
}

#include "controls.moc"
