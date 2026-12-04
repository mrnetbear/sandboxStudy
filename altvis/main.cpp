#include "rootcontrol.h"
#include "settingsserver.h"
#include "visconfig.h"
#include "waveformserver.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QFileInfo>
#include <QTimer>

#include <csignal>
#include <iostream>

namespace {
volatile std::sig_atomic_t stopRequested = 0;
void onSignal(int) { stopRequested = 1; }
}

int main(int argc, char *argv[])
{
    QCoreApplication application(argc, argv);
    // То же имя, что у DAQ-приложения: конфиги лежат в одной папке.
    QCoreApplication::setApplicationName("sandboxStudy");

    QCommandLineParser parser;
    parser.setApplicationDescription("rootVis - waveform and charge spectrum viewer");
    parser.addHelpOption();
    QCommandLineOption configOption(
        {"c", "config"}, "Path to the INI config file.", "file", VisConfig::defaultPath());
    parser.addOption(configOption);
    parser.process(application);

    const QString configPath = parser.value(configOption);

    VisConfig config;
    if (config.load(configPath)) {
        std::cout << "Config loaded: " << configPath.toStdString() << std::endl;
    } else {
        // Файла ещё нет - создаём его со значениями по умолчанию, чтобы его можно было править.
        if (config.save(configPath))
            std::cout << "Default config created: " << configPath.toStdString() << std::endl;
        else
            std::cerr << "Cannot write config: " << configPath.toStdString() << std::endl;
    }

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    RootWidget rootWidget(config);
    WaveformServer server;

    SettingsServer settingsServer(
        [&rootWidget](const DigitizerProtocol::Params &params) {
            const bool applied = rootWidget.applyGateSettings(
                params.channel, params.gateWidth, params.gatePosition);

            if (!applied) {
                std::cerr << "Invalid gate settings: channel=" << params.channel
                          << ", width=" << params.gateWidth
                          << ", position=" << params.gatePosition << std::endl;
                return;
            }

            std::cout << "Gate settings applied: channel=" << params.channel
                      << ", width=" << params.gateWidth << "%"
                      << ", position=" << params.gatePosition << "%" << std::endl;
        });

    if (!settingsServer.listen(config.network.settingsPort)) {
        std::cerr << "Cannot listen on settings port " << config.network.settingsPort
                  << ": " << settingsServer.errorString().toStdString() << std::endl;
        return 1;
    }

    bool displaysDirty = true;

    // Принимаем осциллограммы всех четырёх каналов
    QObject::connect(
        &server, &WaveformServer::waveformReceived, &application,
        [&](const DigitizerProtocol::Event &event) {
            rootWidget.processWaveform(
                event.samples, event.timestamp, event.board, event.channel);
            displaysDirty = true;
        });

    QObject::connect(
        &server, &WaveformServer::protocolError, &application,
        [](const QString &message) {
            std::cerr << "Protocol error: " << message.toStdString() << std::endl;
        });

    if (!server.listen(config.network.dataPort,
                       QHostAddress(config.network.host))) {
        std::cerr << "Cannot listen on " << config.network.host.toStdString()
                  << ":" << config.network.dataPort << std::endl;
        return 1;
    }

    QTimer refreshTimer;
    QObject::connect(
        &refreshTimer, &QTimer::timeout, &application,
        [&] {
            if (stopRequested) {
                application.quit();
                return;
            }

            if (rootWidget.updateRates())
                displaysDirty = true;

            if (displaysDirty) {
                rootWidget.refreshDisplays();
                displaysDirty = false;
            }

            rootWidget.autosaveIfDue();
            rootWidget.processEvents();
        });
    refreshTimer.start(config.display.refreshMs);

    const int result = application.exec();

    // Сохраняем настройки (в т.ч. последние гейты, пришедшие от DAQ-приложения).
    // Данные на диск запишет деструктор rootWidget.
    if (!rootWidget.config().save(configPath))
        std::cerr << "Cannot save config: " << configPath.toStdString() << std::endl;

    return result;
}
