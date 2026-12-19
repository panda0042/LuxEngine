#include "EngineTestSupport.hpp"

using namespace EngineTests;

namespace {
int vulkanValidationMessages = 0;
SDL_LogOutputFunction defaultLogOutput = nullptr;
void* defaultLogData = nullptr;

void SDLCALL CountValidation(void* data, int category, SDL_LogPriority priority,
                             const char* message) {
    if (priority == SDL_LOG_PRIORITY_WARN)
        ++warningMessages;
    if (priority >= SDL_LOG_PRIORITY_ERROR && message && std::strstr(message, "[Vulkan]"))
        ++vulkanValidationMessages;
    if (defaultLogOutput)
        defaultLogOutput(data, category, priority, message);
}
} // namespace

int main(int argc, char** argv) {
    SDL_GetLogOutputFunction(&defaultLogOutput, &defaultLogData);
    SDL_SetLogOutputFunction(CountValidation, defaultLogData);
    try {
        const std::string_view suite = argc > 1 ? argv[1] : "core";
        if (suite == "core")
            Core();
        else if (suite == "physics2d")
            Physics2D();
        else if (suite == "scene")
            Scenes();
        else if (suite == "assets")
            Assets();
        else if (suite == "audio")
            Audio();
        else if (suite == "window")
            WindowEvents();
        else if (suite == "gpu")
            Gpu();
        else if (suite == "render_failures")
            ModernFailures();
        else if (suite == "render_lifetime")
            ModernLifetimes();
        else if (suite == "render_bench")
            RenderingBenchmark();
        else if (suite == "shadows")
            Shadows();
        else if (suite == "hdr")
            HdrEnvironment();
        else if (suite == "pbr")
            Pbr();
        else if (suite == "texture_filter")
            TextureFiltering();
        else if (suite == "lifecycle")
            Lifecycle();
        else if (suite == "multidevice")
            MultiDeviceLifetime();
        else if (suite == "present_completion")
            PresentCompletion();
        else if (suite == "vulkan")
            VulkanSystems();
        else if (suite == "failures")
            Failures();
        else if (suite == "stress")
            Stress();
        else if (suite == "longrun")
            LongRun();
        else if (suite == "security")
            Security();
        else
            throw std::runtime_error("Unknown suite");
        if (vulkanValidationMessages != 0)
            throw std::runtime_error("Vulkan validation reported " +
                                     std::to_string(vulkanValidationMessages) + " error(s)");
        std::cout << suite << ": " << checks << " checks passed\n";
        return 0;
    } catch (const SkipTest& skipped) {
        std::cout << "SKIPPED: " << skipped.what() << '\n';
        return 77;
    } catch (const std::exception& error) {
        std::cerr << "FAILED: " << error.what() << '\n';
        return 1;
    }
}
