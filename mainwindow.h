#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include <QMessageBox>
#include <QProcess>
#include <QFile>
#include <QCloseEvent>
#include <QMessageBox>
#include <QFileDialog>
#include <QDebug>
#include <QIntValidator>
#include <QByteArray>
#include <QTcpSocket>
#include <QTimer>
#include <QSettings>
#include <QStandardPaths>
#include <QSignalBlocker>
#include <array>

#include <unistd.h>

#include "./ui_mainwindow.h"
#include "logger.h"
#include "dialogconnect.h"
#include "dialogsettingvispath.h"
#include "dialogprotocol.h"
#include "digitizeroperation.h"
#include "digitizerprotocol.h"

QT_BEGIN_NAMESPACE
namespace Ui {
class MainWindow;
}
QT_END_NAMESPACE

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    MainWindow(QWidget *parent = nullptr);
    ~MainWindow();
    // Конфиг-файл (INI). Возвращают true при успехе.
    bool loadConfig(const QString &path, bool silent = false);
    bool saveConfig(const QString &path) const;
    bool sendParams(quint16 channel, uint16_t gateWidth, uint16_t gatePosition);
    bool sendChannelMask(int16_t newChannelMask);
    bool sendTriggerMask(int16_t newTriggerMask);

    int16_t getSelectedChannels() const;
    int16_t getSelectedTriggers() const;

protected:
    void closeEvent(QCloseEvent *event) override;

private slots:
    void on_ButtonConnect_clicked();

    // Пункты меню "Файл" подключаются явно в конструкторе (не через имена on_..._triggered)
    void onOpenConfig();
    void onSaveConfig();
    void onSaveConfigAs();

    void on_action_ROOT_triggered();

    void on_action_settings_vis_path_triggered();

    void on_actionProtocol_triggered();

    void on_ButtonDisconnect_clicked();

    void on_ButtonStartStop_clicked();

    void on_lineEditRecordLength_editingFinished();

    void on_lineEditRecordLength_returnPressed();

    void on_lineEditThreshold_returnPressed();

    void on_horizontalSlider_sliderMoved(int position);

    void on_horizontalSliderGateWidth_sliderMoved(int position);

    void on_horizontalSliderGatePosition_sliderMoved(int position);

    void on_lineEditOffset_returnPressed();

    void on_radioButtonECH0_clicked();

    void on_radioButtonECH1_clicked();

    void on_radioButtonECH2_clicked();

    void on_radioButtonECH3_clicked();

    void on_checkBoxW0_stateChanged(int arg1);

    void on_checkBoxW1_stateChanged(int arg1);

    void on_checkBoxW2_stateChanged(int arg1);

    void on_checkBoxW3_stateChanged(int arg1);

    void on_checkBoxT0_stateChanged(int arg1);

    void on_checkBoxT1_stateChanged(int arg1);

    void on_checkBoxT2_stateChanged(int arg1);

    void on_checkBoxT3_stateChanged(int arg1);

private:
    Ui::MainWindow *ui;
    QString pathToVis = "/home/mrnetlex/Documents/Progs/C++/qt-projects/sandboxStudyAlternative/altvis/build/rootVis";
    QString pathToVisConfig;   // необязательно: передаётся визуализатору как --config
    QString pathToConfig;      // текущий конфиг приложения (по умолчанию в AppConfigLocation)
    DigitizerOperation digitizer;

    QString settingsHost = QStringLiteral("127.0.0.1");
    quint16 settingsPort = 46464;

    static QString defaultConfigPath();

    // Перевод между полями UI (мВ) и кодами оцифровщика для канала ch
    int zeroLevel(uint8_t ch) const;
    int uiOffset(uint8_t ch) const;
    int uiThreshold(uint8_t ch) const;
    uint8_t editChannel() const;
    void refreshEditFields();   // показать значения выбранного канала в UI

    void initializeSettingsConnection();
    void flushSettingsPacket();
    void sendAllParams();       // отправить гейты всех 4 каналов визуализатору

    QTcpSocket *settingsSocket = nullptr;
    QTimer *settingsReconnectTimer = nullptr;
    QTimer *settingsSendTimer = nullptr;

    // Последний пакет настроек для каждого канала
    std::array<QByteArray, NUM_CHANNELS> latestSettingsPackets;
    std::array<bool, NUM_CHANNELS> settingsDirty{};
};
#endif // MAINWINDOW_H
