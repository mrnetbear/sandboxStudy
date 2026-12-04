#include "rootcontrol.h"

#include <TAxis.h>
#include <TCollection.h>
#include <TROOT.h>

#include <QDateTime>
#include <QDir>
#include <QFile>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <numeric>

namespace {

// Канвас мог быть закрыт пользователем (крестик окна) - тогда ROOT его уже удалил.
void dropClosedCanvas(TCanvas *&canvas)
{
    if (canvas && !gROOT->GetListOfCanvases()->FindObject(canvas))
        canvas = nullptr;
}

} // namespace

RootWidget::RootWidget(const VisConfig &config)
    : cfg(config)
{
    static int argc = 1;
    static char appName[] = "rootVis";
    static char *argv[] = {appName, nullptr};
    // gApplication создаётся самим ROOT
    new TApplication("rootVis", &argc, argv);
    gROOT->SetBatch(false);

    // Гистограммы не должны привязываться к текущей директории (файлу),
    // иначе они удалятся вместе с ним. Записываем их явно в writeSpectra().
    TH1::AddDirectory(kFALSE);

    for (int ch = 0; ch < NumChannels; ++ch) {
        ChannelState &state = channels[ch];
        state.color = cfg.channels[ch].color;
        state.gateWidthPercent = cfg.channels[ch].gateWidth;
        state.gatePositionPercent = cfg.channels[ch].gatePosition;
    }

    setupCanvases();
    createHistograms();
    // Файл создаётся лениво, при первой пришедшей осциллограмме:
    // без потока данных на диск ничего не пишется.

    lastRateUpdate = std::chrono::steady_clock::now();
    lastAutosave = lastRateUpdate;
}

RootWidget::~RootWidget()
{
    shutdownROOT();
}

void RootWidget::setupCanvases()
{
    waveformCanvas = new TCanvas("waveformCanvas", "Waveforms", 100, 100, 900, 450);
    waveformCanvas->SetGrid();
    energyCanvas = new TCanvas("energyCanvas", "Charge spectra", 1030, 100, 700, 450);
    energyCanvas->SetGrid();
    rateCanvas = new TCanvas("rateCanvas", "Rate", 100, 590, 900, 320);
    rateCanvas->SetGrid();
}

void RootWidget::createHistograms()
{
    for (int ch = 0; ch < NumChannels; ++ch) {
        const std::string name = "energySpectrum_ch" + std::to_string(ch);
        const std::string title = "Charge spectrum CH" + std::to_string(ch) +
                                  ";Baseline-subtracted integral;Counts";
        TH1F *h = new TH1F(name.c_str(), title.c_str(),
                           cfg.spectrum.bins, cfg.spectrum.min, cfg.spectrum.max);
        h->SetLineColor(channels[ch].color);
        h->SetLineWidth(2);
        h->SetStats(false);
        channels[ch].hist = h;
    }
}

// ---------------------------------------------------------------------------
// Выходной файл: одно дерево "events" для всех каналов.
// Одна запись = одна осциллограмма одного канала. Выбор канала:
//   events->Draw("charge", "channel==2");
// ---------------------------------------------------------------------------
bool RootWidget::openOutput()
{
    if (!cfg.output.enabled || outputFailed)
        return false;
    if (outFile)
        return true;

    QDir().mkpath(cfg.output.directory);
    outputPath = QDir(cfg.output.directory).filePath(
        QStringLiteral("%1_%2.root")
            .arg(cfg.output.prefix,
                 QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss")));

    outFile = TFile::Open(outputPath.toStdString().c_str(), "RECREATE");
    if (!outFile || outFile->IsZombie()) {
        std::cerr << "Cannot create output file " << outputPath.toStdString() << std::endl;
        delete outFile;
        outFile = nullptr;
        outputPath.clear();
        outputFailed = true;
        return false;
    }

    outFile->cd();
    tree = new TTree("events", "Waveforms and charge of all channels");
    tree->Branch("entry", &b_entry, "entry/l");
    tree->Branch("channel", &b_channel, "channel/s");
    tree->Branch("board", &b_board, "board/s");
    tree->Branch("timestamp", &b_timestamp, "timestamp/l");
    tree->Branch("baseline", &b_baseline, "baseline/D");
    tree->Branch("charge", &b_charge, "charge/D");
    tree->Branch("gateStart", &b_gateStart, "gateStart/I");
    tree->Branch("gateEnd", &b_gateEnd, "gateEnd/I");
    tree->Branch("nSamples", &b_nSamples, "nSamples/I");
    if (cfg.output.saveWaveforms)
        tree->Branch("samples", &b_samplesPtr);

    std::cout << "Writing data to " << outputPath.toStdString() << std::endl;
    return true;
}

void RootWidget::writeSpectra()
{
    if (!outFile)
        return;
    outFile->cd();
    for (ChannelState &ch : channels) {
        if (ch.hist)
            ch.hist->Write("", TObject::kOverwrite);
    }
}

void RootWidget::saveOutput()
{
    if (!outFile)
        return;
    // Нет новых записей - на диск ничего не пишем
    if (entryCounter == savedEntryCounter)
        return;
    if (tree)
        tree->AutoSave("SaveSelf");
    writeSpectra();
    outFile->Flush();
    savedEntryCounter = entryCounter;
    lastAutosave = std::chrono::steady_clock::now();
}

void RootWidget::autosaveIfDue()
{
    if (!outFile)
        return;
    if (std::chrono::steady_clock::now() - lastAutosave >=
        std::chrono::seconds(cfg.output.autosaveSeconds)) {
        saveOutput();
    }
}

void RootWidget::closeOutput()
{
    if (!outFile)
        return;

    const bool hasData = entryCounter > 0;
    if (hasData) {
        outFile->cd();
        if (tree)
            tree->Write("", TObject::kOverwrite);
        writeSpectra();
    }
    outFile->Close();   // дерево принадлежит файлу и удаляется при закрытии
    delete outFile;
    outFile = nullptr;
    tree = nullptr;
    if (!hasData)       // пустой файл не оставляем
        QFile::remove(outputPath);
}

// ---------------------------------------------------------------------------
// Обработка событий
// ---------------------------------------------------------------------------
void RootWidget::updateGate(ChannelState &ch)
{
    const int sampleCount = static_cast<int>(ch.waveform.size());
    if (sampleCount < 2) {
        ch.gateStart = 0;
        ch.gateEnd = 0;
        return;
    }

    const int widthSamples = std::clamp(
        static_cast<int>(std::lround(sampleCount * ch.gateWidthPercent / 100.0)),
        2, sampleCount);

    const double center = sampleCount * ch.gatePositionPercent / 100.0;
    const int requestedStart =
        static_cast<int>(std::lround(center - widthSamples / 2.0));

    ch.gateStart = std::clamp(requestedStart, 0, sampleCount - widthSamples);
    ch.gateEnd = ch.gateStart + widthSamples;
}

double RootWidget::calculateBaseline(const ChannelState &ch,
                                     const std::vector<double> &samples)
{
    const size_t baselineEnd = std::min(
        samples.size(), static_cast<size_t>(std::max(1, ch.gateStart)));
    if (baselineEnd == 0)
        return 0.0;
    return std::accumulate(samples.begin(), samples.begin() + baselineEnd, 0.0) /
           static_cast<double>(baselineEnd);
}

double RootWidget::calculateEnergy(const ChannelState &ch,
                                   const std::vector<double> &samples,
                                   double baseline)
{
    const int begin = std::clamp(ch.gateStart, 0, static_cast<int>(samples.size()));
    const int end = std::clamp(ch.gateEnd, begin, static_cast<int>(samples.size()));

    double energy = 0.0;
    for (int index = begin; index < end; ++index)
        energy += std::abs(samples[static_cast<size_t>(index)] - baseline);
    return energy;
}

void RootWidget::processWaveform(const QVector<quint16> &samples, quint64 timestamp,
                                 quint16 board, quint16 channel)
{
    if (channel >= NumChannels || samples.size() < 2)
        return;

    ChannelState &ch = channels[channel];

    openOutput();   // no-op, если файл уже открыт или запись выключена

    ch.waveform.assign(samples.begin(), samples.end());
    ch.hasWaveform = true;
    updateGate(ch);

    const double baseline = calculateBaseline(ch, ch.waveform);
    const double charge = calculateEnergy(ch, ch.waveform, baseline);

    ch.hist->Fill(charge);
    ++ch.totalEvents;
    ++ch.eventsThisInterval;

    if (tree) {
        b_entry = entryCounter++;
        b_channel = channel;
        b_board = board;
        b_timestamp = timestamp;
        b_baseline = baseline;
        b_charge = charge;
        b_gateStart = ch.gateStart;
        b_gateEnd = ch.gateEnd;
        b_nSamples = static_cast<Int_t>(samples.size());
        if (cfg.output.saveWaveforms)
            b_samples.assign(samples.begin(), samples.end());
        tree->Fill();
    }
}

bool RootWidget::applyGateSettings(quint16 channel,
                                   quint16 widthPercent,
                                   quint16 positionPercent)
{
    if (channel >= NumChannels ||
        widthPercent < 1 || widthPercent > 100 ||
        positionPercent > 100) {
        return false;
    }

    ChannelState &ch = channels[channel];

    const bool changed = ch.gateWidthPercent != widthPercent ||
                         ch.gatePositionPercent != positionPercent;

    ch.gateWidthPercent = widthPercent;
    ch.gatePositionPercent = positionPercent;
    cfg.channels[channel].gateWidth = widthPercent;
    cfg.channels[channel].gatePosition = positionPercent;

    // Повторная отправка той же конфигурации (например, после переподключения)
    // не должна очищать спектр.
    if (!changed)
        return true;

    // Не смешиваем интегралы с разными окнами; другие каналы не затрагиваем.
    ch.hist->Reset();

    if (ch.hasWaveform)
        updateGate(ch);   // только пересчёт окна: событие в спектр повторно не попадает

    return true;
}

bool RootWidget::updateRates()
{
    const auto now = std::chrono::steady_clock::now();
    if (now - lastRateUpdate < std::chrono::seconds(1))
        return false;

    lastRateUpdate = now;

    // Простой: если событий нет и график уже ушёл в ноль - ничего не меняем и не перерисовываем.
    bool anyActivity = false;
    for (const ChannelState &ch : channels) {
        if (ch.eventsThisInterval > 0 ||
            (!ch.rateHistory.empty() && ch.rateHistory.back() > 0)) {
            anyActivity = true;
            break;
        }
    }
    if (!anyActivity)
        return false;

    const size_t maxLen = static_cast<size_t>(cfg.display.rateHistorySeconds);
    for (ChannelState &ch : channels) {
        ch.rateHistory.push_back(ch.eventsThisInterval);
        ch.eventsThisInterval = 0;
        while (ch.rateHistory.size() > maxLen)
            ch.rateHistory.pop_front();
    }
    return true;
}

// ---------------------------------------------------------------------------
// Рисование
// ---------------------------------------------------------------------------
void RootWidget::drawWaveform()
{
    dropClosedCanvas(waveformCanvas);
    if (!waveformCanvas)
        return;

    double ymin = 1e30, ymax = -1e30;
    size_t xmax = 0;
    bool any = false;
    for (const ChannelState &ch : channels) {
        if (!ch.hasWaveform || ch.waveform.empty())
            continue;
        const auto [lo, hi] = std::minmax_element(ch.waveform.begin(), ch.waveform.end());
        ymin = std::min(ymin, *lo);
        ymax = std::max(ymax, *hi);
        xmax = std::max(xmax, ch.waveform.size());
        any = true;
    }
    if (!any)
        return;

    double margin = 0.05 * (ymax - ymin);
    if (margin <= 0.0)
        margin = 1.0;
    ymin -= margin;
    ymax += margin;

    waveformCanvas->cd();
    waveformCanvas->Clear();      // убирает из пада старые объекты (рамку удаляет сам ROOT)
    waveformObjects.clear();

    waveformCanvas->DrawFrame(0, ymin, static_cast<double>(xmax), ymax,
                              "Latest waveforms;Sample;ADC code");

    auto legend = std::make_unique<TLegend>(0.85, 0.72, 0.98, 0.92);
    legend->SetBorderSize(1);

    for (int c = 0; c < NumChannels; ++c) {
        ChannelState &ch = channels[c];
        if (!ch.hasWaveform || ch.waveform.empty())
            continue;

        auto graph = std::make_unique<TGraph>(static_cast<int>(ch.waveform.size()));
        for (int i = 0; i < static_cast<int>(ch.waveform.size()); ++i)
            graph->SetPoint(i, i, ch.waveform[static_cast<size_t>(i)]);
        graph->SetLineColor(ch.color);
        graph->SetLineWidth(1);
        graph->Draw("L");
        legend->AddEntry(graph.get(), Form("CH%d", c), "l");

        // границы гейта этого канала - пунктиром того же цвета
        const int left = std::clamp(ch.gateStart, 0, static_cast<int>(ch.waveform.size()));
        const int right = std::clamp(ch.gateEnd, left, static_cast<int>(ch.waveform.size()));
        for (int x : {left, right}) {
            auto line = std::make_unique<TLine>(x, ymin, x, ymax);
            line->SetLineColor(ch.color);
            line->SetLineStyle(2);
            line->Draw();
            waveformObjects.push_back(std::move(line));
        }
        waveformObjects.push_back(std::move(graph));
    }

    legend->Draw();
    waveformObjects.push_back(std::move(legend));

    waveformCanvas->Modified();
    waveformCanvas->Update();
}

void RootWidget::drawSpectrum()
{
    dropClosedCanvas(energyCanvas);
    if (!energyCanvas)
        return;

    double maxCount = 0.0;
    for (const ChannelState &ch : channels)
        maxCount = std::max(maxCount, ch.hist->GetMaximum());

    energyCanvas->cd();
    energyCanvas->Clear();
    energyObjects.clear();
    energyCanvas->SetLogy(cfg.spectrum.logY);

    auto legend = std::make_unique<TLegend>(0.65, 0.72, 0.98, 0.92);
    legend->SetBorderSize(1);

    bool first = true;
    for (int c = 0; c < NumChannels; ++c) {
        ChannelState &ch = channels[c];
        ch.hist->SetMaximum(maxCount > 0.0 ? maxCount * 1.15 : 1.0);
        ch.hist->SetMinimum(cfg.spectrum.logY ? 0.5 : 0.0);
        ch.hist->Draw(first ? "hist" : "hist same");
        first = false;
        legend->AddEntry(ch.hist, Form("CH%d (%.0f)", c, ch.hist->GetEntries()), "l");
    }
    legend->Draw();
    energyObjects.push_back(std::move(legend));

    energyCanvas->Modified();
    energyCanvas->Update();
}

void RootWidget::drawRate()
{
    dropClosedCanvas(rateCanvas);
    if (!rateCanvas)
        return;

    int maxRate = 1;
    size_t maxLen = 10;
    for (const ChannelState &ch : channels) {
        for (int r : ch.rateHistory)
            maxRate = std::max(maxRate, r);
        maxLen = std::max(maxLen, ch.rateHistory.size());
    }

    rateCanvas->cd();
    rateCanvas->Clear();
    rateObjects.clear();

    rateCanvas->DrawFrame(0, 0, static_cast<double>(maxLen), maxRate * 1.15,
                          "Rate;Time, s;Events/s");

    auto legend = std::make_unique<TLegend>(0.85, 0.72, 0.98, 0.92);
    legend->SetBorderSize(1);

    for (int c = 0; c < NumChannels; ++c) {
        ChannelState &ch = channels[c];
        if (ch.rateHistory.empty())
            continue;

        auto graph = std::make_unique<TGraph>(static_cast<int>(ch.rateHistory.size()));
        int i = 0;
        for (int rate : ch.rateHistory) {
            graph->SetPoint(i, i, rate);
            ++i;
        }
        graph->SetMarkerStyle(20);
        graph->SetMarkerSize(0.6);
        graph->SetMarkerColor(ch.color);
        graph->SetLineColor(ch.color);
        graph->Draw("LP");
        legend->AddEntry(graph.get(), Form("CH%d", c), "lp");
        rateObjects.push_back(std::move(graph));
    }

    legend->Draw();
    rateObjects.push_back(std::move(legend));

    rateCanvas->Modified();
    rateCanvas->Update();
}

void RootWidget::refreshDisplays()
{
    drawWaveform();
    drawSpectrum();
    drawRate();
}

void RootWidget::processEvents()
{
    gSystem->ProcessEvents();
}

void RootWidget::shutdownROOT()
{
    // Сначала пишем данные на диск, потом освобождаем графику
    closeOutput();

    waveformObjects.clear();
    energyObjects.clear();
    rateObjects.clear();

    for (ChannelState &ch : channels) {
        delete ch.hist;
        ch.hist = nullptr;
    }

    dropClosedCanvas(waveformCanvas);
    dropClosedCanvas(energyCanvas);
    dropClosedCanvas(rateCanvas);
    delete waveformCanvas; waveformCanvas = nullptr;
    delete energyCanvas; energyCanvas = nullptr;
    delete rateCanvas; rateCanvas = nullptr;
}
