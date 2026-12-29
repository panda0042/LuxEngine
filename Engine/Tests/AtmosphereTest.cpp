#include <LuxEngine/Environment/Atmosphere.hpp>
#include <LuxEngine/Environment/EnvironmentMap.hpp>
#include <LuxEngine/Environment/TerrainHeightfield.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
using namespace LuxEngine;

void Check(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

void CheckInvalid(auto operation, const char* message) {
    try {
        operation();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error(message);
}

void CheckSolarLighting() {
    const auto morning = SolarDirection({45, 0, 80, 8});
    const auto noon = SolarDirection({45, 0, 80, 12});
    const auto afternoon = SolarDirection({45, 0, 80, 16});
    const auto night = SolarDirection({45, 0, 80, 0});
    Check(morning.x > .8 && afternoon.x < -.8 && noon.z > .65 && night.y < 0,
          "northern equinox sun rises east, crosses south and sets west");
    Check(noon.y > morning.y && noon.y > afternoon.y &&
              SolarDirection({45, 30, 80, 10}).Dot(noon) > .9999,
          "east longitude advances local solar noon");
    const SolarLocation seoul{37.5665, 126.978, 172, 3.5};
    const auto sun = SolarDirection(seoul);
    Check(std::abs(sun.Dot(sun) - 1.) < 1e-12 && std::abs(sun.x - .013364) < 1e-6 &&
              std::abs(sun.y - .969721) < 1e-6 && std::abs(sun.z - .243850) < 1e-6,
          "NOAA solar angles for Seoul at 03:30 UTC on day 172");
    const auto north = SolarDirection({90, 180, 366, 0, true});
    const auto south = SolarDirection({-90, -180, 366, 0, true});
    Check(std::abs(north.y + .393347) < 1e-6 && std::abs(south.y - .393347) < 1e-6,
          "polar night and daylight on the last day of a leap year");

    const Vec3 up{0, 1, 0};
    const auto high = AtmosphereSolarTransmittance(up, 2, 1);
    const auto low = AtmosphereSolarTransmittance({1, .04, 0}, 2, 1);
    const auto blocked = AtmosphereSolarTransmittance(night, 2, 1);
    Check(high.x > high.z && high.z > low.z && low.x > low.z && low.z > 0,
          "slant sunlight loses more blue light");
    Check(blocked.Dot(blocked) == 0, "ground blocks sunlight at night");
    Check(AtmosphereSolarTransmittance(up, 0, 10).x < high.x &&
              AtmosphereSolarTransmittance(up, 100000, 0).z == 1,
          "aerosols attenuate sunlight below the top of the atmosphere");

    constexpr double bad = std::numeric_limits<double>::quiet_NaN();
    constexpr SolarLocation invalidLocations[] = {
        {91},          {0, -181},     {0, 0, 0}, {0, 0, 366}, {0, 0, 367, 0, true},
        {0, 0, 1, -1}, {0, 0, 1, 24}, {bad},     {0, bad},    {0, 0, 1, bad}};
    for (const auto& invalid : invalidLocations)
        CheckInvalid([&] { SolarDirection(invalid); }, "invalid solar location accepted");
    for (const auto& invalid : {Vec3{}, Vec3{0, bad, 0}, up * 1e-7, up * 1e7})
        CheckInvalid([&] { AtmosphereSolarTransmittance(invalid, 2, 1); },
                     "invalid sun vector accepted");
    for (const double altitude : {-1., 100001., bad})
        CheckInvalid([&] { AtmosphereSolarTransmittance(up, altitude, 1); },
                     "invalid solar altitude accepted");
    for (const double aerosol : {-1., 11., bad})
        CheckInvalid([&] { AtmosphereSolarTransmittance(up, 2, aerosol); },
                     "invalid aerosol density accepted");
    Check(SolarDirection(seoul).Dot(sun) > 1. - 1e-12 &&
              AtmosphereSolarTransmittance(up * 2., 2, 1).z == high.z,
          "valid solar queries recover after invalid inputs and normalize the light direction");
}

Vec3 PanoramaSample(const AtmospherePanorama& image, Vec3 direction) {
    const double pi = std::numbers::pi;
    const auto x =
        std::min(uint32((std::atan2(direction.z, direction.x) / (2 * pi) + .5) * image.width),
                 image.width - 1);
    const auto y = std::min(uint32(std::acos(direction.y) / pi * image.height), image.height - 1);
    const auto index = (size_t(y) * image.width + x) * 3;
    return {image.pixels[index], image.pixels[index + 1], image.pixels[index + 2]};
}

double Brightness(Vec3 color) {
    return color.Dot({.2126, .7152, .0722});
}

void CheckTerrainWatershed() {
    std::array<float, 25> grid{};
    grid[12] = 12;
    TerrainHeightfield hill(5, 5, 2, {-4, -4}, grid);
    Check(hill.Height({0, 0}) == 12 && hill.Height({1, 0}) == 6,
          "heightfield maps metre coordinates");
    hill.Erode({12, .1, .2, .3, .6});
    double mass = 0, flow = 0;
    for (int z = -4; z <= 4; z += 2)
        for (int x = -4; x <= 4; x += 2) {
            mass += hill.Height({double(x), double(z)});
            flow += hill.Drainage({double(x), double(z)});
        }
    Check(std::abs(mass - 12) < .0001 && hill.Height({0, 0}) < 12 && flow > 0,
          "closed watershed transports sediment and conserves terrain volume");
}

void Check8KEnvironment() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();

    struct TemporaryFile {
        std::filesystem::path path;

        ~TemporaryFile() {
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
        }
    } fixture{std::filesystem::temp_directory_path() /
              ("lux-atmosphere-" + std::to_string(stamp) + ".hdr")};

    constexpr int Width = 8192, Height = Width / 2;
    {
        std::ofstream output(fixture.path, std::ios::binary);
        output << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y " << Height << " +X " << Width << '\n';
        std::vector<unsigned char> row{2, 2, Width >> 8, Width & 255};
        for (unsigned char channel : {128, 64, 32, 129})
            for (int remaining = Width; remaining > 0; remaining -= 127) {
                row.push_back(static_cast<unsigned char>(128 + std::min(remaining, 127)));
                row.push_back(channel);
            }
        for (int y = 0; y < Height; ++y)
            output.write(reinterpret_cast<const char*>(row.data()), row.size());
        Check(output.good(), "8K HDR fixture writes");
    }
    const auto bytes = fixture.path.u8string();
    const std::string path(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    std::string error;
    if (!EnvironmentData::ValidateFile(path, error))
        throw std::runtime_error(error);
}
} // namespace

int main() {
    try {
        CheckSolarLighting();
        AtmosphereSettings settings;
        const auto sky = BakeAtmospherePanorama(settings);
        Check(sky.width == 2 * sky.height &&
                  sky.pixels.size() == size_t(sky.width) * sky.height * 3,
              "atmosphere outputs linear 2:1 RGB");
        Check(std::ranges::all_of(sky.pixels,
                                  [](float value) { return std::isfinite(value) && value >= 0; }),
              "atmosphere produces finite positive radiance");
        const auto zenith = PanoramaSample(sky, {0, 1, 0});
        Check(zenith.z > zenith.y && zenith.y > zenith.x && zenith.x > 0,
              "Rayleigh scattering separates visible wavelengths");
        const auto towardSun = settings.sunDirection.Normalized();
        const auto awayFromSun = Vec3{-towardSun.x, towardSun.y, -towardSun.z};
        Check(Brightness(PanoramaSample(sky, towardSun)) >
                  Brightness(PanoramaSample(sky, awayFromSun)) * 1.2,
              "forward aerosol scattering brightens the sunward sky");
        settings.sunDirection = {0, -1, 0};
        settings.observerAltitudeMeters = 0;
        const auto night = BakeAtmospherePanorama(settings);
        Check(Brightness(PanoramaSample(night, {0, 1, 0})) < 1e-5,
              "planet occludes direct solar radiance on its night side");
        settings.aerosolDensity = -1;
        try {
            BakeAtmospherePanorama(settings);
            throw std::runtime_error("invalid atmospheric properties accepted");
        } catch (const std::invalid_argument&) {
        }

        const auto environment = EnvironmentData::Prepare({});
        Check(environment && environment->error.empty(), "built-in sky prepares through IBL");
        const auto& cube = environment->sky;
        const auto plane = size_t(cube.size) * cube.size;
        const auto center = (2 * plane + (cube.size / 2) * cube.size + cube.size / 2) * 4;
        Check(std::abs(cube.pixels[center + 2] - zenith.z) < .02 &&
                  cube.pixels[center + 2] > cube.pixels[center] &&
                  environment->diffuse.layers == 6 && environment->specular.levels == 8,
              "built-in cubemap and environment lighting use the baked atmosphere");
        CheckTerrainWatershed();
        Check8KEnvironment();
        std::cout << "Atmosphere and built-in IBL passed. Zenith radiance " << zenith.x << ' '
                  << zenith.y << ' ' << zenith.z << ", IBL preparation "
                  << environment->preparationMs << " ms\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
