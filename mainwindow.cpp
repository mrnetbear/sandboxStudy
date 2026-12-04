#include "mainwindow.h"

#include <QAction>
#include <QStatusBar>


MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindow)
{
    ui->setupUi(this);
    pathToConfig = defaultConfigPath();
    initializeSettingsConnection();
    this->setFixedSize(800, 700);
    Logger::instance()->setTextEdit(ui->textEdit);
    Logger::instance()->info("Application Started");
    Logger::instance()->info(QString("Qt Version: %1").arg(qVersion()));

    connect(ui->action,   &QAction::triggered, this, &MainWindow::onOpenConfig);
    connect(ui->action_2, &QAction::triggered, this, &MainWindow::onSaveConfig);
    connect(ui->action_3, &QAction::triggered, this, &MainWindow::onSaveConfigAs);

    connect(ui->lineEditRecordLength, &QLineEdit::returnPressed,
            this, &MainWindow::on_lineEditRecordLength_returnPressed);
    connect(ui->lineEditThreshold, &QLineEdit::returnPressed,
            this, &MainWindow::on_lineEditThreshold_returnPressed);

    ui->lineEditRecordLength->setValidator(new QIntValidator(1, 1048576, this));
    ui->lineEditThreshold->setValidator(new QIntValidator(-1024, 1024, this));
    ui->lineEditOffset->setValidator(new QIntValidator(0, 1024, this));

    ui->ButtonDisconnect->setEnabled(false);

    // Enable the digitizer signals
    connect(&digitizer, &DigitizerOperation::progressUpdated,
            [this](QString msg) {
                qDebug() << msg;
            });

    connect(&digitizer, &DigitizerOperation::errorOccurred,
            [this](QString errorMsg) {
                QMessageBox::critical(this, "Digitizer Error", errorMsg);
            });

    connect(&digitizer, &DigitizerOperation::digitizerConnected,
            [this]() {
                QMessageBox::information(this, "Success", "Digitizer connected successfully!");
            });

    connect(&digitizer, &DigitizerOperation::digitizerDisconnected,
            [this]() {
                qDebug() << "Digitizer disconnected";
            });

    connect(&digitizer, &DigitizerOperation::dataAcquired,
            [this](int eventsCount) {
                qDebug() << "Acquired" << eventsCount << "events";
                ui->labelEventsCount->setText(QString(" %1").arg(digitizer.getTotalEventsCount()));
            });

    // Если конфиг уже есть - подхватываем его (тихо). Иначе остаются значения по умолчанию.
    bool configLoaded = false;
    if (QFile::exists(pathToConfig)) {
        configLoaded = loadConfig(pathToConfig, true);
        if (configLoaded)
            Logger::instance()->info("Config loaded: " + pathToConfig);
    }
    if (!configLoaded) {
        refreshEditFields();
        sendAllParams();
    }

    // Подключаемся к визуализатору уже с учётом host/port из конфига
    settingsSocket->connectToHost(settingsHost, settingsPort);
}

MainWindow::~MainWindow()
{
    delete ui;
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    // Автосохранение настроек при выходе
    if (!saveConfig(pathToConfig))
        qWarning() << "Cannot save config to" << pathToConfig;
    QMainWindow::closeEvent(event);
}

QString MainWindow::defaultConfigPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
           + QStringLiteral("/daq.ini");
}

uint8_t MainWindow::editChannel() const
{
    return digitizer.getSelectedEditChannel();
}

// Нулевой уровень в единицах UI: 1024 - offset / 64
int MainWindow::zeroLevel(uint8_t ch) const
{
    return 1024 - static_cast<int>(digitizer.getOffset(ch) / DC_OFFSET_TO_VOLTAGE);
}

int MainWindow::uiOffset(uint8_t ch) const
{
    return zeroLevel(ch);
}

int MainWindow::uiThreshold(uint8_t ch) const
{
    return static_cast<int>(digitizer.getTrigThreshold(ch)) - zeroLevel(ch);
}

void MainWindow::refreshEditFields()
{
    const uint8_t ch = editChannel();

    ui->lineEditRecordLength->setText(QString::number(digitizer.getRecLength()));
    ui->lineEditThreshold->setText(QString::number(uiThreshold(ch)));
    ui->lineEditOffset->setText(QString::number(uiOffset(ch)));

    // setValue не вызывает sliderMoved, поэтому лишних отправок не будет
    ui->horizontalSliderGateWidth->setValue(digitizer.getGateWidth(ch));
    ui->horizontalSliderGatePosition->setValue(digitizer.getGatePosition(ch));
}

int16_t MainWindow::getSelectedChannels() const {
    return ui->checkBoxW0->isChecked() + (ui->checkBoxW1->isChecked() << 1) +
           (ui->checkBoxW2->isChecked() << 2) + (ui->checkBoxW3->isChecked() << 3);
}
int16_t MainWindow::getSelectedTriggers() const {
    return ui->checkBoxT0->isChecked() + (ui->checkBoxT1->isChecked() << 1) +
           (ui->checkBoxT2->isChecked() << 2) + (ui->checkBoxT3->isChecked() << 3);
}

bool MainWindow::sendChannelMask(int16_t newChannelMask){
    digitizer.setChMask(newChannelMask);
    return true;
}

bool MainWindow::sendTriggerMask(int16_t newTriggerMask){
    digitizer.setTrigChMask(newTriggerMask);
    return true;
}

void MainWindow::initializeSettingsConnection()
{
    settingsSocket = new QTcpSocket(this);

    settingsReconnectTimer = new QTimer(this);
    settingsReconnectTimer->setInterval(1000);

    settingsSendTimer = new QTimer(this);
    settingsSendTimer->setSingleShot(true);
    settingsSendTimer->setInterval(40);

    connect(
        settingsReconnectTimer,
        &QTimer::timeout,
        this,
        [this] {
            if (settingsSocket->state() ==
                QAbstractSocket::UnconnectedState) {
                settingsSocket->connectToHost(settingsHost, settingsPort);
            }
        });

    connect(
        settingsSocket,
        &QTcpSocket::connected,
        this,
        [this] {
            // После перезапуска визуализатора повторяем настройки всех каналов.
            for (int ch = 0; ch < NUM_CHANNELS; ++ch)
                settingsDirty[ch] = !latestSettingsPackets[ch].isEmpty();
            flushSettingsPacket();
        });

    connect(
        settingsSendTimer,
        &QTimer::timeout,
        this,
        &MainWindow::flushSettingsPacket);

    // Первое подключение делает конструктор после чтения конфига;
    // таймер подхватывает его, если визуализатор ещё не запущен.
    settingsReconnectTimer->start();
}

bool MainWindow::sendParams(
    quint16 channel,
    uint16_t gateWidth,
    uint16_t gatePosition)
{
    if (channel >= NUM_CHANNELS ||
        gateWidth < 1 || gateWidth > 100 ||
        gatePosition > 100) {
        return false;
    }

    DigitizerProtocol::Params params;
    params.channel = channel;
    params.gateWidth = gateWidth;
    params.gatePosition = gatePosition;

    latestSettingsPackets[channel] =
        DigitizerProtocol::makeParametersPacket(params);
    settingsDirty[channel] = true;

    // Быстрые изменения слайдера объединяются:
    // для каждого канала уходит только последнее состояние.
    settingsSendTimer->start();

    return true;
}

void MainWindow::sendAllParams()
{
    for (uint8_t ch = 0; ch < NUM_CHANNELS; ++ch)
        sendParams(ch, digitizer.getGateWidth(ch), digitizer.getGatePosition(ch));
}

void MainWindow::flushSettingsPacket()
{
    if (settingsSocket->state() != QAbstractSocket::ConnectedState)
        return;

    for (int ch = 0; ch < NUM_CHANNELS; ++ch) {
        if (!settingsDirty[ch] || latestSettingsPackets[ch].isEmpty())
            continue;

        if (settingsSocket->bytesToWrite() > 4096) {
            settingsSendTimer->start();
            return;
        }

        const QByteArray &packet = latestSettingsPackets[ch];
        if (settingsSocket->write(packet) != packet.size()) {
            settingsSocket->abort();
            return;
        }
        settingsDirty[ch] = false;
    }
}

// ---------------------------------------------------------------------------
// Конфиг-файл (INI)
//
//  [Visualizer]  path, config, host, dataPort, settingsPort
//  [Digitizer]   recordLength, channelMask, triggerMask, postTrigger, selectedChannel
//  [Channel0..3] offset (DAC-код), threshold (код АЦП), gateWidth, gatePosition (%)
// ---------------------------------------------------------------------------
bool MainWindow::saveConfig(const QString &path) const
{
    if (path.isEmpty())
        return false;
    QDir().mkpath(QFileInfo(path).absolutePath());

    QSettings s(path, QSettings::IniFormat);
    s.clear();
    s.setValue("General/version", 1);

    s.beginGroup("Visualizer");
    s.setValue("path", pathToVis);
    s.setValue("config", pathToVisConfig);
    s.setValue("host", digitizer.visualizationHost);
    s.setValue("dataPort", digitizer.visualizationPort);
    s.setValue("settingsHost", settingsHost);
    s.setValue("settingsPort", settingsPort);
    s.endGroup();

    s.beginGroup("Digitizer");
    s.setValue("recordLength", digitizer.getRecLength());
    s.setValue("channelMask", digitizer.getChMask());
    s.setValue("triggerMask", digitizer.getTrigChMask());
    s.setValue("postTrigger", digitizer.getPostTrigSize());
    s.setValue("selectedChannel", digitizer.getSelectedEditChannel());
    s.endGroup();

    for (uint8_t ch = 0; ch < NUM_CHANNELS; ++ch) {
        s.beginGroup(QString("Channel%1").arg(ch));
        s.setValue("offset", digitizer.getOffset(ch));
        s.setValue("threshold", digitizer.getTrigThreshold(ch));
        s.setValue("gateWidth", digitizer.getGateWidth(ch));
        s.setValue("gatePosition", digitizer.getGatePosition(ch));
        s.endGroup();
    }

    s.sync();
    return s.status() == QSettings::NoError;
}

bool MainWindow::loadConfig(const QString &path, bool silent)
{
    auto fail = [&](const QString &text) {
        if (silent)
            Logger::instance()->warning(text);
        else
            QMessageBox::warning(this, "Error", text);
        return false;
    };

    if (!QFile::exists(path))
        return fail("Config file is missed. Check the path and try again.");

    QSettings s(path, QSettings::IniFormat);
    if (s.status() != QSettings::NoError)
        return fail("Cannot read the config file.");

    // Параметры, которые применяются к железу только при конфигурации,
    // нельзя менять при открытом/работающем оцифровщике.
    const bool locked = digitizer.isConfigured() || digitizer.getAcquiringStatus();

    auto readPort = [&s](const QString &key, quint16 def) {
        bool ok = false;
        const uint v = s.value(key, def).toUInt(&ok);
        return (ok && v > 0 && v <= 65535) ? static_cast<quint16>(v) : def;
    };

    s.beginGroup("Visualizer");
    pathToVis = s.value("path", pathToVis).toString();
    pathToVisConfig = s.value("config", pathToVisConfig).toString();
    digitizer.setVisualizationEndpoint(
        s.value("host", digitizer.visualizationHost).toString(),
        readPort("dataPort", digitizer.visualizationPort));
    const QString newSettingsHost = s.value("settingsHost", settingsHost).toString();
    const quint16 newSettingsPort = readPort("settingsPort", settingsPort);
    s.endGroup();

    if (newSettingsHost != settingsHost || newSettingsPort != settingsPort) {
        settingsHost = newSettingsHost;
        settingsPort = newSettingsPort;
        settingsSocket->abort();   // таймер переподключит уже по новому адресу
    }

    s.beginGroup("Digitizer");
    const uint32_t recLength = s.value("recordLength", digitizer.getRecLength()).toUInt();
    uint32_t chMask = s.value("channelMask", digitizer.getChMask()).toUInt() & 0xFU;
    uint32_t trigMask = s.value("triggerMask", digitizer.getTrigChMask()).toUInt() & 0xFU;
    const uint postTrig = qBound(0u, s.value("postTrigger", digitizer.getPostTrigSize()).toUInt(), 100u);
    const int selected = qBound(0, s.value("selectedChannel", digitizer.getSelectedEditChannel()).toInt(), NUM_CHANNELS - 1);
    s.endGroup();

    if (chMask == 0)   chMask = digitizer.getChMask();     // хотя бы один канал
    if (trigMask == 0) trigMask = digitizer.getTrigChMask();

    if (!locked) {
        if (recLength > 0)
            digitizer.setRecLength(recLength);
        digitizer.setChMask(chMask);
    } else {
        Logger::instance()->warning(
            "Digitizer is connected: record length, masks, offsets and thresholds "
            "from the config are skipped. Disconnect and load the config again.");
    }
    digitizer.setTrigChMask(trigMask);
    digitizer.setPostTrigSize(static_cast<uint16_t>(postTrig));
    digitizer.setSelectedEditChannel(static_cast<uint8_t>(selected));

    for (uint8_t ch = 0; ch < NUM_CHANNELS; ++ch) {
        s.beginGroup(QString("Channel%1").arg(ch));
        const uint32_t offset = s.value("offset", digitizer.getOffset(ch)).toUInt();
        const uint32_t threshold = s.value("threshold", digitizer.getTrigThreshold(ch)).toUInt();
        const uint width = qBound(1u, s.value("gateWidth", digitizer.getGateWidth(ch)).toUInt(), 100u);
        const uint position = qBound(1u, s.value("gatePosition", digitizer.getGatePosition(ch)).toUInt(), 99u);
        s.endGroup();

        if (!locked) {
            digitizer.setOffset(ch, offset);
            digitizer.setTrigThreshold(ch, threshold);
        }
        digitizer.setGatePosition(ch, static_cast<uint16_t>(position));
        digitizer.setGateWidth(ch, static_cast<uint16_t>(width));
    }

    // Обновляем UI без побочных срабатываний слотов stateChanged
    {
        const QSignalBlocker b0(ui->checkBoxW0), b1(ui->checkBoxW1),
            b2(ui->checkBoxW2), b3(ui->checkBoxW3);
        const uint32_t m = digitizer.getChMask();
        ui->checkBoxW0->setChecked(m & 0x1);
        ui->checkBoxW1->setChecked(m & 0x2);
        ui->checkBoxW2->setChecked(m & 0x4);
        ui->checkBoxW3->setChecked(m & 0x8);
    }
    {
        const QSignalBlocker b0(ui->checkBoxT0), b1(ui->checkBoxT1),
            b2(ui->checkBoxT2), b3(ui->checkBoxT3);
        const uint16_t m = digitizer.getTrigChMask();
        ui->checkBoxT0->setChecked(m & 0x1);
        ui->checkBoxT1->setChecked(m & 0x2);
        ui->checkBoxT2->setChecked(m & 0x4);
        ui->checkBoxT3->setChecked(m & 0x8);
    }
    ui->horizontalSlider->setValue(digitizer.getPostTrigSize());
    ui->radioButtonECH0->setChecked(selected == 0);
    ui->radioButtonECH1->setChecked(selected == 1);
    ui->radioButtonECH2->setChecked(selected == 2);
    ui->radioButtonECH3->setChecked(selected == 3);

    refreshEditFields();
    sendAllParams();
    return true;
}

void MainWindow::on_ButtonConnect_clicked()
{
    //ui->ButtonConnect->setEnabled(false);
    //ui->ButtonDisconnect->setEnabled(true);
    // Открываем и настраиваем оцифровщик
    if (!digitizer.openDigitizer()) {
        Logger::instance()->error("Failed to open digitizer");
        //delete dlgConnect;
        return;
    }else{
        Logger::instance()->info("Digitizer opened successfully");
    }

    if (!digitizer.configureDigitizer()) {
        digitizer.closeDigitizer();
        //delete dlgConnect;
        return;
    }

    // Оцифровщик мог округлить offset/порог - показываем фактические значения
    refreshEditFields();

    // Обновляем UI - показываем статус
    ui->ButtonConnect->setEnabled(false);
    ui->ButtonDisconnect->setEnabled(true);
    //ui->ButtonStartStop->setText("Stop");
    ui->labelStatus->setText("CONNECTED");
}

void MainWindow::on_ButtonDisconnect_clicked()
{
    digitizer.stopAcquisition();
    digitizer.closeDigitizer();

    ui->ButtonConnect->setEnabled(true);
    ui->ButtonDisconnect->setEnabled(false);
    ui->ButtonStartStop->setText("Start");
    ui->labelStatus->setText("DISCONNECTED");
}


void MainWindow::on_ButtonStartStop_clicked()
{
    if (digitizer.getAcquiringStatus()) {
        digitizer.stopAcquisition();
        ui->ButtonStartStop->setText("Start");
        Logger::instance()->info("Data aquisition stopped.");
    } else if (digitizer.startAcquisition()) {
        ui->ButtonStartStop->setText("Stop");
        Logger::instance()->info("Data aquisition started.");
    }
}

void MainWindow::onOpenConfig()
{
    const QString fileName = QFileDialog::getOpenFileName(
        this, "Открыть конфиг", QFileInfo(pathToConfig).absolutePath(),
        "Config (*.ini *.conf);;Все файлы (*)");
    if (fileName.isEmpty())
        return;

    if (loadConfig(fileName)) {
        pathToConfig = fileName;
        Logger::instance()->info("Config loaded: " + fileName);
    }
}

void MainWindow::onSaveConfig()
{
    if (saveConfig(pathToConfig))
    {
        Logger::instance()->info("Config saved: " + pathToConfig);
        statusBar()->showMessage("Config saved: " + pathToConfig, 5000);
    } else
        QMessageBox::warning(this, "Error", "Cannot save the config file: " + pathToConfig);
}

void MainWindow::onSaveConfigAs()
{
    const QString fileName = QFileDialog::getSaveFileName(
        this, "Сохранить конфиг как", pathToConfig,
        "Config (*.ini *.conf);;Все файлы (*)");
    if (fileName.isEmpty())
        return;

    if (saveConfig(fileName)) {
        pathToConfig = fileName;
        Logger::instance()->info("Config saved: " + fileName);
        statusBar()->showMessage("Config saved: " + fileName, 5000);
    } else {
        QMessageBox::warning(this, "Error", "Cannot save the config file: " + fileName);
    }
}

void MainWindow::on_action_ROOT_triggered()
{
    // Сохраняем актуальные настройки, чтобы визуализатор и это приложение
    // работали с одним и тем же файлом конфигурации.
    saveConfig(pathToConfig);

    QStringList args;
    if (!pathToVisConfig.isEmpty())
        args << "--config" << pathToVisConfig;

    if (!QProcess::startDetached(pathToVis, args)) {
        QMessageBox::warning(this, "Error!",
                             "Cannot open a ROOT application. Check the path and try again.");
    } else {
        qDebug() << "ROOT application started at:" << pathToVis;
    }
}

void MainWindow::on_action_settings_vis_path_triggered()
{
    DialogSettingVisPath *dlgSettingVisPath = new DialogSettingVisPath(this);

    dlgSettingVisPath -> setModal(true);
    dlgSettingVisPath -> setPathToFile(pathToVis);
    dlgSettingVisPath -> setText(pathToVis);
    dlgSettingVisPath -> exec();

    pathToVis = dlgSettingVisPath->getPathToFile();
    delete(dlgSettingVisPath);
}


void MainWindow::on_actionProtocol_triggered()
{
    DialogProtocol *dlgProtocol = new DialogProtocol();

    dlgProtocol -> setModal(true);

    dlgProtocol->exec();

    delete(dlgProtocol);
}





void MainWindow::on_lineEditRecordLength_editingFinished()
{

}


void MainWindow::on_lineEditRecordLength_returnPressed()
{
    bool ok = false;
    const uint32_t value = ui->lineEditRecordLength->text().toInt(&ok);
    if (!ok || !digitizer.setRecLength(value))
        ui->lineEditRecordLength->setText(QString::number(digitizer.getRecLength()));
}

void MainWindow::on_lineEditThreshold_returnPressed()
{
    const uint8_t ch = editChannel();
    bool ok = false;
    const int32_t value = ui->lineEditThreshold->text().toInt(&ok);
    const int32_t code = value + zeroLevel(ch);

    if (!ok || code > 1024 || code < 0 || value > 1024 ||
        !digitizer.setTrigThreshold(ch, static_cast<uint32_t>(code))) {
        ui->lineEditThreshold->setText(QString::number(uiThreshold(ch)));
        return;
    }
    qDebug() << "Channel" << ch << "current threshold: " << digitizer.getTrigThreshold(ch);
}

void MainWindow::on_horizontalSlider_sliderMoved(int position)
{
    digitizer.setPostTrigSize(position);
    qDebug() << "Current Post trigger size: " << digitizer.getPostTrigSize();
}


void MainWindow::on_horizontalSliderGateWidth_sliderMoved(int position)
{
    const uint8_t ch = editChannel();
    if (!position) {
        position = 1;
        ui->horizontalSliderGateWidth->setSliderPosition(position);
    }
    digitizer.setGateWidth(ch, position);
    sendParams(ch, digitizer.getGateWidth(ch), digitizer.getGatePosition(ch));
    qDebug() << "Channel" << ch << "Gate Width: " << digitizer.getGateWidth(ch);
}


void MainWindow::on_horizontalSliderGatePosition_sliderMoved(int position)
{
    const uint8_t ch = editChannel();
    if (!position) {
        ui->horizontalSliderGatePosition->setSliderPosition(1);
    } else if (position == 100){
        ui->horizontalSliderGatePosition->setSliderPosition(99);
    }
    digitizer.setGatePosition(ch, position);
    sendParams(ch, digitizer.getGateWidth(ch), digitizer.getGatePosition(ch));
    ui->horizontalSliderGateWidth->setSliderPosition(digitizer.getGateWidth(ch));
    qDebug() << "Channel" << ch << "Gate Position: " << digitizer.getGatePosition(ch)
             << "Gate Width: " << digitizer.getGateWidth(ch);
}


void MainWindow::on_lineEditOffset_returnPressed()
{
    const uint8_t ch = editChannel();
    bool ok = false;
    const int32_t value = ui->lineEditOffset->text().toInt(&ok);
    int32_t newThreshold = uiThreshold(ch) + value;   // порог сдвигается вместе с нулём
    if (newThreshold > 1023) newThreshold = 1023;
    if (newThreshold < 0) newThreshold = 0;

    if (!ok || !digitizer.setOffset(ch, (1024 - value) * DC_OFFSET_TO_VOLTAGE)) {
        ui->lineEditOffset->setText(QString::number(uiOffset(ch)));
        return;
    }

    digitizer.setTrigThreshold(ch, newThreshold);
    ui->lineEditThreshold->setText(QString::number(uiThreshold(ch)));
    qDebug() << "Channel" << ch << "threshold:" << digitizer.getTrigThreshold(ch)
             << "DC Offset:" << digitizer.getOffset(ch);
}

void MainWindow::on_radioButtonECH0_clicked()
{
    digitizer.setSelectedEditChannel(0);
    refreshEditFields();
    qDebug() << "Selected Channel" << digitizer.getSelectedEditChannel();
}

void MainWindow::on_radioButtonECH1_clicked()
{
    digitizer.setSelectedEditChannel(1);
    refreshEditFields();
    qDebug() << "Selected Channel" << digitizer.getSelectedEditChannel();
}

void MainWindow::on_radioButtonECH2_clicked()
{
    digitizer.setSelectedEditChannel(2);
    refreshEditFields();
    qDebug() << "Selected Channel" << digitizer.getSelectedEditChannel();
}

void MainWindow::on_radioButtonECH3_clicked()
{
    digitizer.setSelectedEditChannel(3);
    refreshEditFields();
    qDebug() << "Selected Channel" << digitizer.getSelectedEditChannel();
}


void MainWindow::on_checkBoxW0_stateChanged(int arg1)
{
    sendChannelMask(getSelectedChannels());
    if (!getSelectedChannels()) ui->checkBoxW0->setCheckState(Qt::Checked);
    qDebug() << getSelectedChannels() << " to " << digitizer.getChMask();
}


void MainWindow::on_checkBoxW1_stateChanged(int arg1)
{
    sendChannelMask(getSelectedChannels());
    if (!getSelectedChannels()) ui->checkBoxW1->setCheckState(Qt::Checked);
    qDebug() << getSelectedChannels() << " to " << digitizer.getChMask();
}


void MainWindow::on_checkBoxW2_stateChanged(int arg1)
{
    sendChannelMask(getSelectedChannels());
    if (!getSelectedChannels()) ui->checkBoxW2->setCheckState(Qt::Checked);
    qDebug() << getSelectedChannels() << " to " << digitizer.getChMask();
}


void MainWindow::on_checkBoxW3_stateChanged(int arg1)
{
    sendChannelMask(getSelectedChannels());
    if (!getSelectedChannels()) ui->checkBoxW3->setCheckState(Qt::Checked);
    qDebug() << getSelectedChannels() << " to " << digitizer.getChMask();
}


void MainWindow::on_checkBoxT0_stateChanged(int arg1)
{
    sendTriggerMask(getSelectedTriggers());
    if (!getSelectedTriggers()) ui->checkBoxT0->setCheckState(Qt::Checked);
    qDebug() << getSelectedTriggers() << " to " << digitizer.getTrigChMask();
}


void MainWindow::on_checkBoxT1_stateChanged(int arg1)
{
    sendTriggerMask(getSelectedTriggers());
    if (!getSelectedTriggers()) ui->checkBoxT1->setCheckState(Qt::Checked);
    qDebug() << getSelectedTriggers() << " to " << digitizer.getTrigChMask();
}


void MainWindow::on_checkBoxT2_stateChanged(int arg1)
{
    sendTriggerMask(getSelectedTriggers());
    if (!getSelectedTriggers()) ui->checkBoxT2->setCheckState(Qt::Checked);
    qDebug() << getSelectedTriggers() << " to " << digitizer.getTrigChMask();
}


void MainWindow::on_checkBoxT3_stateChanged(int arg1)
{
    sendTriggerMask(getSelectedTriggers());
    if (!getSelectedTriggers()) ui->checkBoxT3->setCheckState(Qt::Checked);
    qDebug() << getSelectedTriggers() << " to " << digitizer.getTrigChMask();
}

