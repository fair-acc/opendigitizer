#include "App.hpp"

#include <complex>

#include <gnuradio-4.0/BlockRegistry.hpp>
#include <gnuradio-4.0/basic/ConverterBlocks.hpp>
#include <gnuradio-4.0/basic/SignalGenerator.hpp>
#include <gnuradio-4.0/filter/time_domain_filter.hpp>

#ifndef __EMSCRIPTEN__
// gr-digitizers is a native-only run-time dependency (PicoScope SDK, USB); unavailable under emscripten.
#include <fair/picoscope/Picoscope.hpp>
#include <fair/picoscope/Picoscope4000a.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#endif

#if !defined(__EMSCRIPTEN__) || defined(OD_WASM_STATIC_BLOCKLIBS)
#include <gnuradio-4.0/GrAnalogBlocks.hpp>
#include <gnuradio-4.0/GrAudioBlocks.hpp>
#if defined(OD_ACOUSTIC_CAMERA)
#include <gnuradio-4.0/GrLocalisationBlocks.hpp>
#endif
#include <gnuradio-4.0/GrBasicBlocks.hpp>
#include <gnuradio-4.0/GrCoreBlocks.hpp>
#include <gnuradio-4.0/GrDigitalBlocks.hpp>
#include <gnuradio-4.0/GrElectricalBlocks.hpp>
#include <gnuradio-4.0/GrFileIoBlocks.hpp>
#include <gnuradio-4.0/GrFilterBlocks.hpp>
#include <gnuradio-4.0/GrFourierBlocks.hpp>
#include <gnuradio-4.0/GrHttpBlocks.hpp>
#include <gnuradio-4.0/GrMathBlocks.hpp>
#include <gnuradio-4.0/GrTestingBlocks.hpp>
#include <gnuradio-4.0/sdr/RTL2832Source.hpp>

#include "blocks/ImControlRTL2832Connect.hpp"
#include "components/RDSView.hpp"
#endif

namespace gr::od {

#ifndef __EMSCRIPTEN__
namespace {
/// opens a PicoScope 4000A only while one is plugged in that no program uses: otherwise PicoSDK's ps4000aOpenUnitProgress
/// waits on an internal lock for ever, and the dashboard could no longer be closed; the scope is found within a second of being free
struct Picoscope4000aWhenFree : fair::picoscope::Picoscope4000a {
    static PICO_STATUS openUnitAsync(std::int16_t* status, const std::string& serialNumber) {
        static std::atomic<std::chrono::steady_clock::rep> nextScan{0};
        const auto                                         now = std::chrono::steady_clock::now();
        if (now.time_since_epoch().count() < nextScan.load()) {
            return PICO_OK; // the status stays "not open": polled again
        }
        const bool isFree = [] {
            std::error_code error;
            for (auto entry = std::filesystem::directory_iterator("/sys/bus/usb/devices", error); !error && entry != std::filesystem::directory_iterator{}; entry.increment(error)) {
                std::string     vendor;
                std::error_code driverError;
                if (std::ifstream(entry->path() / "idVendor") >> vendor; vendor == "0ce9") { // Pico Technology, as /etc/udev/rules.d/95-pico.rules of PicoSDK
                    const std::filesystem::path firstInterface = entry->path().string() + ":1.0";
                    if (!std::filesystem::exists(firstInterface / "driver", driverError)) { // Linux binds a device in use to its driver "usbfs"
                        return true;
                    }
                }
            }
            return static_cast<bool>(error); // when the bus cannot be listed, PicoSDK decides
        }();
        if (isFree) {
            return fair::picoscope::Picoscope4000a::openUnitAsync(status, serialNumber);
        }
        nextScan = (now + std::chrono::seconds(1)).time_since_epoch().count();
        return PICO_OK;
    }
};
static_assert(fair::picoscope::PicoscopeImplementationLike<Picoscope4000aWhenFree>);
} // namespace
#endif

// on WASM dynload the Gr* blocklibs arrive as SIDE_MODULE plugins; natively and WASM-static they are linked in and registered here
void registerAppBlocks(gr::BlockRegistry& blockRegistry) {
#if !defined(__EMSCRIPTEN__) || defined(OD_WASM_STATIC_BLOCKLIBS)
    gr::blocklib::initGrCoreBlocks(blockRegistry);
    gr::blocklib::initGrBasicBlocks(blockRegistry);
    gr::blocklib::initGrElectricalBlocks(blockRegistry);
    gr::blocklib::initGrFileIoBlocks(blockRegistry);
    gr::blocklib::initGrFilterBlocks(blockRegistry);
    gr::blocklib::initGrFourierBlocks(blockRegistry);
    gr::blocklib::initGrHttpBlocks(blockRegistry);
    gr::blocklib::initGrMathBlocks(blockRegistry);
    gr::blocklib::initGrTestingBlocks(blockRegistry);
    gr::blocklib::initGrAnalogBlocks(blockRegistry);
    gr::blocklib::initGrAudioBlocks(blockRegistry);
    gr::blocklib::initGrDigitalBlocks(blockRegistry);
    charts::registerChart<charts::RDSView>(blockRegistry);
    registerWithIdPrefix<ImControlRTL2832Connect>(blockRegistry, kDigitizerUiIdPrefix);
    std::ignore = blockRegistry.insert<gr::blocks::sdr::RTL2832Source<std::complex<float>>>();
#endif
#if defined(OD_ACOUSTIC_CAMERA)
    gr::blocklib::initGrLocalisationBlocks(blockRegistry);
#endif

    // decimating BasicFilterProto variants: the ratio is the Resampling<in,out> template integers, and the gr::filter blocklib registers only the <1,1> identity (used by PulsedPowerDemo.grc)
    std::ignore = blockRegistry.insert<gr::filter::BasicFilterProto<float, gr::Resampling<100UZ, 1UZ, false>>, "gr::filter::BasicFilterProto<float32, gr::Resampling<100, 1, false>>">();
    std::ignore = blockRegistry.insert<gr::filter::BasicFilterProto<float, gr::Resampling<10UZ, 1UZ, false>>, "gr::filter::BasicFilterProto<float32, gr::Resampling<10, 1, false>>">();
    std::ignore = blockRegistry.insert<gr::filter::BasicFilterProto<float, gr::Resampling<1UZ, 1UZ, false>>, "gr::filter::BasicFilterProto<float32, gr::Resampling<1, 1, false>>">();
    std::ignore = blockRegistry.insert<gr::filter::BasicFilterProto<gr::UncertainValue<float>, gr::Resampling<1UZ, 1UZ, false>>, "gr::filter::BasicFilterProto<gr::UncertainValue<float32>, gr::Resampling<1, 1, false>>">();

#ifndef __EMSCRIPTEN__
    std::ignore = blockRegistry.insert<fair::picoscope::Picoscope<float, Picoscope4000aWhenFree>, "fair::picoscope::Picoscope<float32, fair::picoscope::Picoscope4000a>">();
    std::ignore = blockRegistry.insert<fair::picoscope::Picoscope<gr::DataSet<float>, Picoscope4000aWhenFree>, "fair::picoscope::Picoscope<gr::DataSet<float32>, fair::picoscope::Picoscope4000a>">();
#endif
}

} // namespace gr::od
