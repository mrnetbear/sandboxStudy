#ifndef VISCONFIG_H
#define VISCONFIG_H

#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QString>
#include <QStandardPaths>

#include <algorithm>
#include <array>

// Настройки визуализатора rootVis. Хранятся в INI-файле.
//
//  [Network]   host, dataPort, settingsPort
//  [Output]    enabled, directory, prefix, saveWaveforms, autosaveSeconds
//  [Spectrum]  bins, min, max, logY
//  [Display]   refreshMs, rateHistorySeconds
//  [Channel0..3]  gateWidth, gatePosition (в процентах), color (индекс цвета ROOT)
struct VisConfig
{
    static constexpr int NumChannels = 4;

    struct Network {
        QString host = QStringLiteral("127.0.0.1");
        quint16 dataPort = 45454;
        quint16 settingsPort = 46464;
    } network;

    struct Output {
        bool enabled = true;           // писать .root-файл с деревом
        QString directory = QStringLiteral(".");
        QString prefix = QStringLiteral("run");
        bool saveWaveforms = true;     // писать массив отсчётов в каждое событие
        int autosaveSeconds = 30;      // период сброса дерева и спектров на диск
    } output;

    struct Spectrum {
        int bins = 2048;
        double min = 0.0;
        double max = 1.0e5;
        bool logY = false;
    } spectrum;

    struct Display {
        int refreshMs = 50;
        int rateHistorySeconds = 60;
    } display;

    struct Channel {
        int gateWidth = 50;
        int gatePosition = 50;
        int color = 0;                 // 0 = взять цвет по умолчанию
    };
    std::array<Channel, NumChannels> channels{};

    VisConfig()
    {
        // kBlue+1, kRed+1, kGreen+2, kMagenta+1 (индексы цветов ROOT)
        channels[0].color = 601;
        channels[1].color = 633;
        channels[2].color = 418;
        channels[3].color = 617;
    }

    static QString defaultPath()
    {
        return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
               + QStringLiteral("/rootVis.ini");
    }

    bool load(const QString &path)
    {
        if (!QFileInfo::exists(path))
            return false;

        QSettings s(path, QSettings::IniFormat);
        if (s.status() != QSettings::NoError)
            return false;

        auto port = [&s](const QString &key, quint16 def) {
            bool ok = false;
            const uint v = s.value(key, def).toUInt(&ok);
            return (ok && v > 0 && v <= 65535) ? static_cast<quint16>(v) : def;
        };

        s.beginGroup("Network");
        network.host = s.value("host", network.host).toString();
        network.dataPort = port("dataPort", network.dataPort);
        network.settingsPort = port("settingsPort", network.settingsPort);
        s.endGroup();

        s.beginGroup("Output");
        output.enabled = s.value("enabled", output.enabled).toBool();
        output.directory = s.value("directory", output.directory).toString();
        output.prefix = s.value("prefix", output.prefix).toString();
        output.saveWaveforms = s.value("saveWaveforms", output.saveWaveforms).toBool();
        output.autosaveSeconds = std::max(1, s.value("autosaveSeconds", output.autosaveSeconds).toInt());
        s.endGroup();

        s.beginGroup("Spectrum");
        spectrum.bins = std::clamp(s.value("bins", spectrum.bins).toInt(), 10, 100000);
        spectrum.min = s.value("min", spectrum.min).toDouble();
        spectrum.max = s.value("max", spectrum.max).toDouble();
        if (!(spectrum.max > spectrum.min)) {
            spectrum.min = 0.0;
            spectrum.max = 1.0e5;
        }
        spectrum.logY = s.value("logY", spectrum.logY).toBool();
        s.endGroup();

        s.beginGroup("Display");
        display.refreshMs = std::clamp(s.value("refreshMs", display.refreshMs).toInt(), 10, 5000);
        display.rateHistorySeconds = std::clamp(
            s.value("rateHistorySeconds", display.rateHistorySeconds).toInt(), 5, 3600);
        s.endGroup();

        for (int ch = 0; ch < NumChannels; ++ch) {
            s.beginGroup(QString("Channel%1").arg(ch));
            channels[ch].gateWidth = std::clamp(s.value("gateWidth", channels[ch].gateWidth).toInt(), 1, 100);
            channels[ch].gatePosition = std::clamp(s.value("gatePosition", channels[ch].gatePosition).toInt(), 0, 100);
            channels[ch].color = std::max(1, s.value("color", channels[ch].color).toInt());
            s.endGroup();
        }
        return true;
    }

    bool save(const QString &path) const
    {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QSettings s(path, QSettings::IniFormat);
        s.clear();

        s.beginGroup("Network");
        s.setValue("host", network.host);
        s.setValue("dataPort", network.dataPort);
        s.setValue("settingsPort", network.settingsPort);
        s.endGroup();

        s.beginGroup("Output");
        s.setValue("enabled", output.enabled);
        s.setValue("directory", output.directory);
        s.setValue("prefix", output.prefix);
        s.setValue("saveWaveforms", output.saveWaveforms);
        s.setValue("autosaveSeconds", output.autosaveSeconds);
        s.endGroup();

        s.beginGroup("Spectrum");
        s.setValue("bins", spectrum.bins);
        s.setValue("min", spectrum.min);
        s.setValue("max", spectrum.max);
        s.setValue("logY", spectrum.logY);
        s.endGroup();

        s.beginGroup("Display");
        s.setValue("refreshMs", display.refreshMs);
        s.setValue("rateHistorySeconds", display.rateHistorySeconds);
        s.endGroup();

        for (int ch = 0; ch < NumChannels; ++ch) {
            s.beginGroup(QString("Channel%1").arg(ch));
            s.setValue("gateWidth", channels[ch].gateWidth);
            s.setValue("gatePosition", channels[ch].gatePosition);
            s.setValue("color", channels[ch].color);
            s.endGroup();
        }

        s.sync();
        return s.status() == QSettings::NoError;
    }
};

#endif // VISCONFIG_H
