#pragma once

#include <QDBusServiceWatcher>
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QStringList>
#include <QThread>
#include <QTimer>

class SystemAccess final : public QObject {
    Q_OBJECT

public:
    explicit SystemAccess(QObject *parent = nullptr);
    static bool installed();
    static bool authorized();
    bool busy() const;
    QString error() const { return errorMessage; }
    void authorize();

signals:
    void changed();

private:
    QProcess process;
    QString errorMessage;
};

struct SensorReading {
    int cpuTemp = -1;   // degrees C, -1 when unknown
    int gpuTemp = -1;
    int cpuMHz = -1;
    QList<int> fans;    // RPM
};
Q_DECLARE_METATYPE(SensorReading)

// Reads CPU/GPU temperatures, fan speeds and the average CPU clock from hwmon.
// Laptop firmware sensors (Dell/Alienware WMI) can take several milliseconds per
// file, so the reads run on a worker thread and arrive through readingChanged().
class Sensors final : public QObject {
    Q_OBJECT

public:
    explicit Sensors(QObject *parent = nullptr);
    ~Sensors() override;
    SensorReading reading() const { return last; }
    bool available() const { return hasSensors; }
    QString summary() const;   // one line for menus and tooltips
    QStringList lines() const; // detail lines for Settings

signals:
    void readingChanged();

private:
    QThread thread;
    QObject *worker = nullptr;
    SensorReading last;
    bool hasSensors = false;
};

class PowerProfiles final : public QObject {
    Q_OBJECT

public:
    explicit PowerProfiles(QObject *parent = nullptr);
    static QString label(const QString &profile);
    static QStringList modes();
    QStringList available() const;
    QString current() const;
    QString systemProfile() const;
    QString details() const;
    QString error() const { return errorMessage; }
    bool managed() const;
    bool applying() const;
    bool busy() const;
    bool needsAccess(const QString &profile) const;
    const Sensors &sensors() const { return sensorReader; }
    void refresh();
    void select(const QString &profile);

signals:
    void changed();
    void applied(bool success);

private slots:
    void profilesChanged(const QString &interface, const QVariantMap &changes, const QStringList &invalidated);

private:
    void run(const QString &profile = {});
    void finished(int code);
    void complete(bool success);

    QProcess process;
    QDBusServiceWatcher service;
    Sensors sensorReader;
    QTimer poll;
    QJsonObject status;
    QString operation;
    QString errorMessage;
    bool pendingRefresh = false;
};

// Runs BleachBit with the options ticked in BleachBit. Scheduling is a systemd
// user service that runs once per day before the desktop starts its apps, plus
// an optional 05:00 timer. Nothing stays resident in the toolbox.
class Cleaner final : public QObject {
    Q_OBJECT

public:
    explicit Cleaner(QObject *parent = nullptr);
    static bool available();
    static bool scheduled();
    static bool dailyTimer();
    // Installs or removes the user units. Returns an error message, empty on success.
    static QString schedule(bool atLogin, bool daily);
    bool busy() const;
    QString lastResult() const;
    QString previewResult() const { return previewText; }
    QString error() const { return errorMessage; }
    void preview();
    void cleanNow();

signals:
    void changed();

private:
    void start(const QString &mode);

    QProcess process;
    QString running;
    QString previewText;
    QString errorMessage;
};

class TouchpadEdges final : public QObject {
    Q_OBJECT

public:
    explicit TouchpadEdges(QObject *parent = nullptr);
    ~TouchpadEdges() override;
    static QString unavailableReason();
    bool active() const { return ready; }
    bool running() const;
    QString error() const { return errorMessage; }
    void start();
    void stop();

signals:
    void changed();

private:
    void messages();
    void confirmDevice();
    void finished(int code);
    void shortcut(const QString &action);

    QProcess process;
    QDBusServiceWatcher compositor;
    QTimer retry;
    QString device;
    QString errorMessage;
    bool ready = false;
    bool stopping = false;
    int attempts = 0;
};

