#ifndef ROOTCONTROL_H
#define ROOTCONTROL_H

#include <QString>
#include <QVector>
#include <QtGlobal>

#include <TApplication.h>
#include <TCanvas.h>
#include <TFile.h>
#include <TGraph.h>
#include <TH1F.h>
#include <TLegend.h>
#include <TLine.h>
#include <TString.h>
#include <TSystem.h>
#include <TTree.h>

#include <array>
#include <chrono>
#include <deque>
#include <memory>
#include <utility>
#include <vector>

#include "visconfig.h"

// Визуализация и запись данных для 4 каналов оцифровщика.
//  - все осциллограммы на одном канвасе, каждый канал своим цветом;
//  - зарядовые спектры четырёх каналов на одном канвасе;
//  - все события (осциллограмма + заряд) пишутся в одно дерево TTree "events"
//    в одном .root-файле; там же лежат гистограммы energySpectrum_ch0..3.
class RootWidget
{
public:
    static constexpr int NumChannels = VisConfig::NumChannels;

    explicit RootWidget(const VisConfig &config);
    ~RootWidget();

    void processWaveform(const QVector<quint16> &samples, quint64 timestamp,
                         quint16 board, quint16 channel);

    // Применить гейт (в процентах) для одного канала. Спектр этого канала сбрасывается.
    bool applyGateSettings(quint16 channel,
                           quint16 widthPercent,
                           quint16 positionPercent);

    bool updateRates();          // true, если график скорости счёта изменился
    void refreshDisplays();
    void processEvents();

    void saveOutput();           // сбросить дерево и спектры на диск
    void autosaveIfDue();
    void shutdownROOT();

    const VisConfig &config() const { return cfg; }
    QString outputFileName() const { return outputPath; }

private:
    struct ChannelState {
        std::vector<double> waveform;
        bool hasWaveform = false;

        int gateWidthPercent = 50;
        int gatePositionPercent = 50;
        int gateStart = 0;
        int gateEnd = 0;

        int color = 1;
        TH1F *hist = nullptr;

        quint64 totalEvents = 0;
        int eventsThisInterval = 0;
        std::deque<int> rateHistory;
    };

    void setupCanvases();
    void createHistograms();
    bool openOutput();          // создаёт файл при первом событии
    void closeOutput();
    void writeSpectra();

    void drawWaveform();
    void drawSpectrum();
    void drawRate();

    static void updateGate(ChannelState &ch);
    static double calculateBaseline(const ChannelState &ch,
                                    const std::vector<double> &samples);
    static double calculateEnergy(const ChannelState &ch,
                                  const std::vector<double> &samples,
                                  double baseline);

    VisConfig cfg;
    std::array<ChannelState, NumChannels> channels;

    TCanvas *waveformCanvas = nullptr;
    TCanvas *energyCanvas = nullptr;
    TCanvas *rateCanvas = nullptr;

    // Объекты, нарисованные на канвасах и пересоздаваемые при каждом обновлении
    std::vector<std::unique_ptr<TObject>> waveformObjects;
    std::vector<std::unique_ptr<TObject>> energyObjects;
    std::vector<std::unique_ptr<TObject>> rateObjects;

    // --- выходной файл ---
    TFile *outFile = nullptr;
    TTree *tree = nullptr;
    QString outputPath;
    bool outputFailed = false;
    std::chrono::steady_clock::time_point lastAutosave;

    // ветки дерева
    UShort_t b_channel = 0;
    UShort_t b_board = 0;
    ULong64_t b_timestamp = 0;
    ULong64_t b_entry = 0;      // сквозной номер принятой осциллограммы
    Double_t b_baseline = 0.0;
    Double_t b_charge = 0.0;
    Int_t b_gateStart = 0;
    Int_t b_gateEnd = 0;
    Int_t b_nSamples = 0;
    std::vector<UShort_t> b_samples;
    std::vector<UShort_t> *b_samplesPtr = &b_samples;
    quint64 entryCounter = 0;
    quint64 savedEntryCounter = 0;   // сколько записей уже сброшено на диск

    std::chrono::steady_clock::time_point lastRateUpdate;
};

#endif // ROOTCONTROL_H
