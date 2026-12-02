#pragma once

#include <LuxEngine/Application.hpp>
#include <RainyCreek/CreekRenderer.hpp>
#include <RainyCreek/CreekState.hpp>
#include <RainyCreek/Options.hpp>
#include <RainyCreek/OrbitController.hpp>
#include <chrono>
#include <memory>
#include <optional>
#include <vector>

namespace RainyCreek {

class CreekApplication final : public LuxEngine::Application {
public:
    CreekApplication(Options options, Catalog catalog);
    ~CreekApplication() override;
    int RunSample();
    void OnEvent(LuxEngine::Event& event) override;

private:
    void OnInit() override;
    void OnUpdate(double dt) override;
    void OnRender(float elapsedSeconds) override;
    void OnFramePresented() override;
    void OnShutdown() override;
    void UpdateWindowTitle();
    bool EnvironmentReady() const;
    void UpdateCamera(double renderTime, float elapsedSeconds);
    void Execute(Command command);
    void SmokeStep();
    void RecordBenchmark(double milliseconds);
    void PrintBenchmark();
    void WriteBenchmarkTrace() const;

    struct BenchmarkTraceRow {
        LuxEngine::GpuFrameStats stats;
        double simulationTime = 0;
        double runFrameMs = 0;
        double afterRenderToPresentMs = 0;
        std::optional<double> presentReturnIntervalMs;
        unsigned skippedFrames = 0;
        bool waterEnabled = false;
    };

    Options options_;
    Catalog catalog_;
    CreekState state_;
    OrbitController orbit_;
    CreekRenderer renderer_;
    unsigned rendered_ = 0;
    unsigned monitor_ = 0;
    bool cinematic_ = false;
    bool enhanced_ = true;
    bool vsync_ = true;
    bool captureReady_ = false;
    bool benchmarkPresented_ = false;
    bool orbiting_ = false;
    bool panning_ = false;
    std::optional<OrbitState> cinematicStart_;
    std::optional<float> cinematicStartTime_;
    std::optional<unsigned> lastSmokeStep_;
    float mouseX_ = 0;
    float mouseY_ = 0;
    std::optional<std::chrono::steady_clock::time_point> environmentWait_;
    std::vector<double> benchmarkFrameMs_;
    std::vector<BenchmarkTraceRow> benchmarkTrace_;
    std::chrono::steady_clock::time_point benchmarkPresentReturn_;
    std::chrono::steady_clock::time_point benchmarkRenderEnd_;
    std::optional<std::chrono::steady_clock::time_point> previousBenchmarkPresentReturn_;
    unsigned benchmarkTraceSkipped_ = 0;
    unsigned benchmarkWidth_ = 0;
    unsigned benchmarkHeight_ = 0;
    LuxEngine::uint64 benchmarkFirstFrame_ = 0;
    LuxEngine::uint64 benchmarkGpuFrame_ = 0;
    LuxEngine::uint64 benchmarkRayInstanceAllocations_ = 0;
    LuxEngine::uint64 benchmarkRayInstanceReuses_ = 0;
    unsigned benchmarkGpuSamples_ = 0;
    unsigned benchmarkShadowSamples_ = 0;
    double benchmarkGpuMs_ = 0;
    double benchmarkShadowMs_ = 0;
    double benchmarkDrawCalls_ = 0;
    double benchmarkUploadWaitMs_ = 0;
    double benchmarkUploadBytes_ = 0;
};

int RunRainyCreek(int argc, char** argv);

} // namespace RainyCreek
