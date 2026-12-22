#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wnull-dereference" // OpenCMW headers
#endif

#include <Client.hpp>
#include <IoSerialiserCmwLight.hpp>
#include <IoSerialiserJson.hpp>
#include <IoSerialiserYAML.hpp>
#include <IoSerialiserYaS.hpp>
#include <RestClient.hpp>
#include <majordomo/Broker.hpp>
#include <majordomo/Settings.hpp>
#include <majordomo/Worker.hpp>
#include <zmq/ZmqUtils.hpp>

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include <gnuradio-4.0/basic/StreamToDataSet.hpp>
#include <gnuradio-4.0/fourier/fft.hpp>
#include <gnuradio-4.0/meta/UnitTestHelper.hpp>
#include <gnuradio-4.0/meta/formatter.hpp>

#include <array>
#include <boost/ut.hpp>
#include <format>
#include <limits>
#include <print>

#include "GnuRadioAcquisitionWorker.hpp"
#include "GnuRadioFlowgraphWorker.hpp"

#include "CountSource.hpp"

template<typename T>
struct ForeverSource : public gr::Block<ForeverSource<T>> {
    gr::PortOut<T> out;

    GR_MAKE_REFLECTABLE(ForeverSource, out);

    gr::work::Status processBulk(gr::OutputSpanLike auto& output) noexcept {
        output.publish(output.size());
        return gr::work::Status::OK;
    }
};

template<typename Registry>
void registerTestBlocks(Registry& registry) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
    std::ignore = registry.template insert<CountSource<float>>();
    std::ignore = registry.template insert<ForeverSource<float>>();
    opendigitizer::registerDataSinkBlocks(registry);
    std::ignore = registry.template insert<gr::blocks::fft::FFT<float, gr::DataSet<float>>>();
    std::ignore = registry.template insert<gr::basic::StreamToDataSet<float>, "gr::basic::StreamToDataSet<float32>">();
#pragma GCC diagnostic pop
}

namespace magic_enum::customize {
template<typename opendigitizer::gnuradio::SignalType>
constexpr bool enumFormatEnabled() noexcept {
    return true;
}
} // namespace magic_enum::customize

namespace opendigitizer::gnuradio {
constexpr std::ostream& operator<<(std::ostream& os, const opendigitizer::gnuradio::SignalType& t) { return os << std::format("{}", t); }
} // namespace opendigitizer::gnuradio

using namespace opencmw;
using namespace opendigitizer::gnuradio;
using namespace std::chrono_literals;
using namespace std::string_literals;
using namespace boost::ut;
using namespace boost::ut::literals;

namespace {
std::vector<float> getIota(std::size_t n, float first = 0.f) {
    std::vector<float> v(n);
    std::iota(v.begin(), v.end(), first);
    return v;
}

client::ClientContext makeClient(zmq::Context& ctx) {
    std::vector<std::unique_ptr<client::ClientBase>> clients;
    clients.emplace_back(std::make_unique<client::MDClientCtx>(ctx, 20ms, ""));
    clients.emplace_back(std::make_unique<client::RestClient>(client::DefaultContentTypeHeader(MIME::BINARY), opencmw::client::VerifyServerCertificates(false)));
    return client::ClientContext{std::move(clients)};
}

constexpr auto kPollInterval = 100ms;

void waitUntilNoPrint(auto condition) {
    while (!condition()) {
        std::this_thread::sleep_for(kPollInterval);
    }
}

void waitUntil(auto condition, std::source_location location = std::source_location::current()) {
    std::println("waiting for condition at {}:{}", location.file_name(), location.line());
    waitUntilNoPrint(condition);
}

template<typename T>
std::span<T> samplesForSignalIndex(MultiArray<T, 2>& arr, size_t signalInd) {
    const size_t nSamples = arr.dimensions()[1];
    return std::span<T>(arr.elements().data() + signalInd * nSamples, nSamples);
}

template<typename T>
std::span<const T> samplesForSignalIndex(const MultiArray<T, 2>& arr, size_t signalInd) {
    const size_t nSamples = arr.dimensions()[1];
    return std::span<const T>(arr.elements().data() + signalInd * nSamples, nSamples);
}

void checkAcquisitionMeta(const Acquisition& acq, std::size_t signalCount, std::size_t sampleCount, const std::vector<std::string>& names, const std::vector<std::string>& units, const std::vector<std::string>& quantities, //
    const std::vector<float>& rangeMin, const std::vector<float>& rangeMax, std::string_view configStr, std::source_location location = std::source_location::current()) {
    const auto nSignals = static_cast<std::uint32_t>(signalCount);
    const auto nSamples = static_cast<std::uint32_t>(sampleCount);

    std::string configAndLoc = std::format("\n{} \ncheckAcquisitionMeta() at {}:{}", configStr, location.file_name(), location.line());

    expect(eq(acq.channelValues.n(0), nSignals)) << configAndLoc;
    expect(eq(acq.channelValues.n(1), nSamples)) << configAndLoc;
    expect(eq(acq.channelValues.elements().size(), nSignals * nSamples)) << configAndLoc;
    expect(eq(acq.channelErrors.n(0), nSignals)) << configAndLoc;
    expect(eq(acq.channelErrors.n(1), nSamples)) << configAndLoc;
    expect(eq(acq.channelErrors.elements().size(), nSignals * nSamples)) << configAndLoc;

    if (!names.empty()) {
        expect(eq(acq.channelNames.size(), nSignals)) << configAndLoc;
        expect(eq(acq.channelNames, names)) << configAndLoc;
    }
    if (!units.empty()) {
        expect(eq(acq.channelUnits.size(), nSignals)) << configAndLoc;
        expect(eq(acq.channelUnits, units)) << configAndLoc;
    }
    if (!quantities.empty()) {
        expect(eq(acq.channelQuantities.size(), nSignals)) << configAndLoc;
        expect(eq(acq.channelQuantities, quantities)) << configAndLoc;
    }
    if (!rangeMin.empty()) {
        expect(eq(acq.channelRangeMin.size(), nSignals)) << configAndLoc;
        expect(eq(acq.channelRangeMin, rangeMin)) << configAndLoc;
    }
    if (!rangeMax.empty()) {
        expect(eq(acq.channelRangeMax.size(), nSignals)) << configAndLoc;
        expect(eq(acq.channelRangeMax, rangeMax)) << configAndLoc;
    }
}

void checkTimeAxis(const Acquisition& acq, float sampleRate, std::string_view configStr, std::source_location location = std::source_location::current()) {
    std::string configAndLoc = std::format("\n{} \ncheckTimeAxis() at {}:{}", configStr, location.file_name(), location.line());

    expect(eq(acq.channelTimeSinceRefTrigger.size(), static_cast<std::size_t>(acq.channelValues.n(1)))) << configAndLoc;

    const float ts = 1.f / sampleRate;
    for (std::size_t i = 0; i < acq.channelTimeSinceRefTrigger.size(); ++i) {
        expect(eq(acq.channelTimeSinceRefTrigger[i], static_cast<float>(i) * ts)) << configAndLoc;
    }
}

void checkDnsEntries(std::vector<SignalEntry> lastDnsEntries, const std::vector<SignalType>& types, const std::vector<std::string>& names, const std::vector<std::string>& units, //
    const std::vector<std::string>& quantities, const std::vector<float>& sampleRates, std::string_view configStr, std::source_location location = std::source_location::current()) {
    std::string configAndLoc = std::format("\n{} \ncheckDnsEntries() at {}:{}", configStr, location.file_name(), location.line());

    std::ranges::sort(lastDnsEntries, {}, &SignalEntry::name);

    if (!types.empty()) {
        expect(eq(lastDnsEntries.size(), types.size())) << configAndLoc;
        expect(eq(lastDnsEntries | std::views::transform([](const auto& dnsEntry) { return dnsEntry.type; }), types)) << configAndLoc;
    }
    if (!names.empty()) {
        expect(eq(lastDnsEntries.size(), names.size())) << configAndLoc;
        expect(eq(lastDnsEntries | std::views::transform([](const auto& dnsEntry) { return dnsEntry.name; }), names)) << configAndLoc;
    }
    if (!units.empty()) {
        expect(eq(lastDnsEntries.size(), units.size())) << configAndLoc;
        expect(eq(lastDnsEntries | std::views::transform([](const auto& dnsEntry) { return dnsEntry.unit; }), units)) << configAndLoc;
    }
    if (!quantities.empty()) {
        expect(eq(lastDnsEntries.size(), quantities.size())) << configAndLoc;
        expect(eq(lastDnsEntries | std::views::transform([](const auto& dnsEntry) { return dnsEntry.quantity; }), quantities)) << configAndLoc;
    }
    if (!sampleRates.empty()) {
        expect(eq(lastDnsEntries.size(), sampleRates.size())) << configAndLoc;
        expect(eq(lastDnsEntries | std::views::transform([](const auto& dnsEntry) { return dnsEntry.sampleRate.value_or(0.f); }), sampleRates)) << configAndLoc;
    }
}

[[nodiscard]] bool dnsEntriesMatch(                 //
    std::vector<SignalEntry>        lastDnsEntries, //
    const std::vector<SignalType>&  types,          //
    const std::vector<std::string>& names,          //
    const std::vector<std::string>& units,          //
    const std::vector<std::string>& quantities,     //
    const std::vector<float>&       sampleRates     //
) {
    std::ranges::sort(lastDnsEntries, {}, &SignalEntry::name);
    const auto matches = [&lastDnsEntries](const auto& expected, auto projection) { return expected.empty() || std::ranges::equal(lastDnsEntries | std::views::transform(projection), expected); };
    return matches(types, &SignalEntry::type)             //
           && matches(names, &SignalEntry::name)          //
           && matches(units, &SignalEntry::unit)          //
           && matches(quantities, &SignalEntry::quantity) //
           && matches(sampleRates, [](const SignalEntry& dnsEntry) { return dnsEntry.sampleRate.value_or(0.f); });
}

struct ThreadsafeSignalEntries {
    std::mutex               mutex;
    std::vector<SignalEntry> lastNonEmpty;

    void setSignalEntriesIfAny(std::vector<SignalEntry> entries) {
        if (!entries.empty()) {
            std::lock_guard lock(mutex);
            lastNonEmpty = std::move(entries);
        }
    }

    [[nodiscard]] std::vector<SignalEntry> getLastSignalEntries() {
        std::lock_guard lock(mutex);
        return lastNonEmpty;
    }
};

gr::property_map makeFairTimingTagMap(std::uint64_t triggerTime, int eventNumber, std::optional<int> chainIndex = {}, std::optional<int> sequenceIndex = {}, std::optional<int> processIndex = {}, std::optional<int> timingGroupID = {}) {
    gr::property_map metaInfo;
    metaInfo.emplace("EVENT-NO", eventNumber);
    if (chainIndex) {
        metaInfo.emplace("BPCID", *chainIndex);
    }
    if (sequenceIndex) {
        metaInfo.emplace("SID", *sequenceIndex);
    }
    if (processIndex) {
        metaInfo.emplace("BPID", *processIndex);
    }
    if (timingGroupID) {
        metaInfo.emplace("GID", *timingGroupID);
    }

    gr::property_map tagMap;
    tagMap.emplace(gr::tag::kTriggerTime, triggerTime);
    tagMap.emplace(gr::tag::kContext, "FAIR-TIMING:C=1.S=1.P=1.T=1");
    tagMap.emplace(gr::tag::kTriggerMetaInfo, metaInfo);
    return tagMap;
}

gr::property_map makeStreamingTriggerTagMap(std::uint64_t triggerTime, std::string_view name = "trigger") {
    gr::property_map tagMap;
    tagMap.emplace(gr::tag::kTriggerName, name);
    tagMap.emplace(gr::tag::kTriggerTime, triggerTime);
    return tagMap;
}

void checkStreamingTimestamp(const Acquisition& acq, std::int64_t expected, std::string_view referenceName = "trigger") {
    expect(eq(acq.refTriggerStamp.value(), expected));
    expect(eq(acq.acqLocalTimeStamp.value(), expected));
    expect(eq(acq.refTriggerName.value(), referenceName));
}
} // namespace

struct TestConfig {
    enum class Protocol { http, mds };
    enum class Serializer { YaS, CmwLight, Json };

    Protocol   protocol   = Protocol::mds;
    Serializer serializer = Serializer::YaS;

    std::string toString() const { return std::format("TestConfig(protocol: {}, serializer: {})", magic_enum::enum_name(protocol), magic_enum::enum_name(serializer)); }
};

struct TestApp {
    using AcqWorker = GnuRadioAcquisitionWorker<"/GnuRadio/Acquisition", description<"Provides data acquisition updates">>;
    using FgWorker  = GnuRadioFlowGraphWorker<AcqWorker, "/GnuRadio/FlowGraph", description<"Provides access to flow graph">>;

    inline static constexpr std::uint16_t    kHttpPort = 12347;
    inline static constexpr std::string_view kHttpHost = "https://127.0.0.1:12347";
    inline static constexpr std::string_view kMdpHost  = "mdp://127.0.0.1:12346";
    inline static constexpr std::string_view kMdsHost  = "mds://127.0.0.1:12345";

    TestConfig config;

    gr::BlockRegistry       registry;
    bool                    testBlocksRegistered = (registerTestBlocks(registry), true);
    majordomo::Broker<>     broker               = majordomo::Broker<>("/PrimaryBroker");
    AcqWorker               acqWorker            = AcqWorker(broker, &registry, 50ms);
    FgWorker                fgWorker             = FgWorker(broker, &registry, {}, acqWorker);
    std::jthread            brokerThread;
    std::jthread            acqWorkerThread;
    std::jthread            fgWorkerThread;
    zmq::Context            ctx;
    client::ClientContext   client = makeClient(ctx);
    ThreadsafeSignalEntries dnsEntries;

    TestApp() {
        const auto brokerPubAddress = broker.bind(URI<>(std::string(kMdsHost)));
        expect((brokerPubAddress.has_value() == "bound successful"_b));
        const auto brokerRouterAddress = broker.bind(URI<>(std::string(kMdpHost)));
        expect((brokerRouterAddress.has_value() == "bound successful"_b));
        using namespace opencmw::majordomo;
        opencmw::majordomo::rest::Settings restSettings;

        restSettings.certificateFilePath = getEnvironmentVariable("OPENCMW_REST_CERT_FILE", "demo_public.crt");
        restSettings.keyFilePath         = getEnvironmentVariable("OPENCMW_REST_PRIVATE_KEY_FILE", "demo_private.key");
        std::println("Using certificate file: {}", restSettings.certificateFilePath.string());
        std::println("Using private key file: {}", restSettings.keyFilePath.string());
        restSettings.port      = kHttpPort;
        restSettings.protocols = opencmw::majordomo::rest::Protocol::Http2;
        if (auto rc = broker.bindRest(restSettings); !rc) {
            std::println(std::cerr, "Could not bind REST bridge: {}", rc.error());
        }
        acqWorker.setUpdateSignalEntriesCallback([this](std::vector<SignalEntry> entries) { dnsEntries.setSignalEntriesIfAny(std::move(entries)); });

        brokerThread    = std::jthread([this] { broker.run(); });
        acqWorkerThread = std::jthread([this] { acqWorker.run(); });
        fgWorkerThread  = std::jthread([this] { fgWorker.run(); });
        waitUntil([this] { return opendigitizerServiceHasAcquisitionAndFlowgraph(); });
    }

    [[nodiscard]] bool opendigitizerServiceHasAcquisitionAndFlowgraph() {
        std::atomic<bool> receivedReply = false;
        std::string       services;
        client.get(URI(std::string(kMdpHost) + "/mmi.service"s), [&](const mdp::Message& reply) {
            services      = reply.data.asString();
            receivedReply = true;
        });
        // this is nested ie. called inside of another waitUntil, so no need to print for both
        waitUntilNoPrint([&receivedReply] { return receivedReply.load(); });
        return services.contains(AcqWorker::name) && services.contains(FgWorker::name);
    }

    void waitForNumSubscriptions(std::size_t count, std::source_location location = std::source_location::current()) {
        waitUntil([this, count] { return acqWorker.activeSubscriptions().size() >= count; }, location);
    }

    void expectDnsEntries(                                                         //
        const std::vector<SignalType>&  types,                                     //
        const std::vector<std::string>& names,                                     //
        const std::vector<std::string>& units,                                     //
        const std::vector<std::string>& quantities,                                //
        const std::vector<float>&       sampleRates,                               //
        std::string_view                configStr,                                 //
        std::source_location            location = std::source_location::current() //
    ) {
        waitUntil([&] { return dnsEntriesMatch(dnsEntries.getLastSignalEntries(), types, names, units, quantities, sampleRates); }, location);
        checkDnsEntries(dnsEntries.getLastSignalEntries(), types, names, units, quantities, sampleRates, configStr, location);
    }

    std::string getEnvironmentVariable(const char* name, std::string_view defaultValue) {
        if (auto value = std::getenv(name); value) {
            return std::string(value);
        } else {
            return std::string(defaultValue);
        }
    };

    void subscribeClient(std::string_view relativeUri, std::function<void(const Acquisition&)>&& handlerFnc) {
        std::string_view host          = config.protocol == TestConfig::Protocol::http ? kHttpHost : kMdsHost;
        std::string      serializerStr = "";
        if (config.serializer == TestConfig::Serializer::Json) {
            serializerStr = "&contentType=application/json";
        } else if (config.serializer == TestConfig::Serializer::CmwLight) {
            serializerStr = "&contentType=application/cmwlight";
        }
        const auto uri = URI(std::format("{}{}{}", host, relativeUri, serializerStr));

        client.subscribe(uri, [cfg = config, handler = std::move(handlerFnc)](const mdp::Message& update) {
            std::println("Client 'received message protocol:{} from service '{}' for topic '{}'", update.protocolName, update.serviceName, update.topic.str());
            if (update.error != "") {
                return;
            }
            Acquisition acq;
            IoBuffer    buffer(update.data);
            try {
                DeserialiserInfo result;
                if (cfg.serializer == TestConfig::Serializer::YaS) {
                    result = deserialise<opencmw::YaS, ProtocolCheck::ALWAYS>(buffer, acq);
                } else if (cfg.serializer == TestConfig::Serializer::Json) {
                    result = deserialise<opencmw::Json, ProtocolCheck::IGNORE>(buffer, acq);
                } else if (cfg.serializer == TestConfig::Serializer::CmwLight) {
                    result = deserialise<opencmw::CmwLight, ProtocolCheck::IGNORE>(buffer, acq);
                }
                if (!result.exceptions.empty()) {
                    throw result.exceptions.front();
                }
                handler(acq);
            } catch (const ProtocolException& e) {
                std::println(std::cerr, "Parsing failed: {}", e.what());
                throw;
            }
        });
    }

    void setGrc(std::string_view kGrc, auto callback) {
        opendigitizer::flowgraph::Flowgraph fg{std::string(kGrc), {}};
        gr::Message                         message = gr::message::make(gr::message::Command::Set, {.endpoint = "ReplaceGraphGRC"});
        opendigitizer::flowgraph::storeFlowgraphToMessage(fg, message);

        const auto serialisedMessage = serialiseMessage(message);

        opendigitizer::flowgraph::SerialisedFlowgraphMessage serialised;
        serialised.data = serialisedMessage;

        IoBuffer buffer;
        opencmw::serialise<opencmw::Json>(buffer, serialised);

        std::print("Sending ReplaceGraphGRC message to the service {}\n", buffer.asString());
        client.set(URI(std::string(kMdpHost) + "/GnuRadio/FlowGraph"s), std::move(callback), std::move(buffer));
    }

    void setGrc(std::string_view kGrc) {
        std::atomic<bool> receivedReply = false;
        setGrc(kGrc, [&](const auto& reply) {
            expect(eq(reply.error, std::string{}));
            expect(!reply.data.empty());
            receivedReply = true;
        });
        waitUntil([&receivedReply] { return receivedReply.load(); });
    }

    ~TestApp() {
        client.stop();
        broker.shutdown();
        brokerThread.join();
        acqWorkerThread.join();
        fgWorkerThread.join();
    }
};

const boost::ut::suite GnuRadioWorker_tests = [] {
    using enum TestConfig::Protocol;
    using enum TestConfig::Serializer;
    constexpr std::array kTestConfigs{
        TestConfig{http, YaS},
        TestConfig{http, Json},
        TestConfig{http, CmwLight},
        TestConfig{mds, YaS},
        TestConfig{mds, Json},
        TestConfig{mds, CmwLight},
    };

    "Streaming"_test = [](auto config) {
        constexpr std::string_view kGrc = R"(
blocks:
  - id: CountSource<float32>
    parameters:
      name: count_up
      n_samples: 100000
      signal_unit: "Unit_Up"
      signal_quantity: "Quantity_Up"
      signal_min: 0
      signal_max: 99
  - id: CountSource<float32>
    parameters:
      name: count_down
      n_samples: 100000
      initial_value: 99999
      direction: down
      signal_unit: "Unit_Down"
      signal_quantity: "Quantity_Down"
      signal_min: 0
      signal_max: 99
  - id: opendigitizer::DataSink<float32>
    parameters:
      name: test_sink_up
      signal_name: "Signal_Up"
  - id: opendigitizer::DataSink<float32>
    parameters:
      name: test_sink_down
      signal_name: "Signal_Down"
connections:
  - [count_up, 0, test_sink_up, 0]
  - [count_down, 0, test_sink_down, 0]
)";
        TestApp                    test;
        test.config = config;

        constexpr std::size_t    kExpectedSamples = 100'000; // this number should be greater than the buffer size to ensure that the metadata is propagated
        const std::vector<float> expectedUpData   = getIota(kExpectedSamples);
        auto                     expectedDownData = expectedUpData;
        std::reverse(expectedDownData.begin(), expectedDownData.end());

        std::vector<float>       receivedUpData;
        std::atomic<std::size_t> receivedUpCount = 0;

        test.subscribeClient("/GnuRadio/Acquisition?channelNameFilter=Signal_Up", [&receivedUpData, &receivedUpCount, &config](const auto& acq) {
            const auto samples = samplesForSignalIndex(acq.channelValues, 0);
            checkAcquisitionMeta(acq, 1UZ, samples.size(), {"Signal_Up"}, {"Unit_Up"}, {"Quantity_Up"}, {0.f}, {99.f}, config.toString());
            receivedUpData.insert(receivedUpData.end(), samples.begin(), samples.end());
            receivedUpCount = receivedUpData.size();
        });

        std::vector<float>       receivedDownData;
        std::atomic<std::size_t> receivedDownCount = 0;
        test.subscribeClient("/GnuRadio/Acquisition?channelNameFilter=Signal_Down", [&receivedDownData, &receivedDownCount, &config](const auto& acq) {
            const auto samples = samplesForSignalIndex(acq.channelValues, 0);
            checkAcquisitionMeta(acq, 1UZ, samples.size(), {"Signal_Down"}, {"Unit_Down"}, {"Quantity_Down"}, {0.f}, {99.f}, config.toString());
            receivedDownData.insert(receivedDownData.end(), samples.begin(), samples.end());
            receivedDownCount = receivedDownData.size();
        });

        test.waitForNumSubscriptions(2UZ);
        test.setGrc(kGrc);
        waitUntil([&] { return receivedUpCount >= kExpectedSamples && receivedDownCount >= kExpectedSamples; });

        expect(eq(receivedUpData.size(), kExpectedSamples)) << config.toString();
        expect(eq(receivedUpData, expectedUpData)) << config.toString();
        expect(eq(receivedDownData.size(), kExpectedSamples)) << config.toString();
        expect(eq(receivedDownData, expectedDownData)) << config.toString();

        test.expectDnsEntries({SignalType::Plain, SignalType::Plain}, {"Signal_Down", "Signal_Up"}, {"Unit_Down", "Unit_Up"}, {"Quantity_Down", "Quantity_Up"}, {}, config.toString());
    } | kTestConfigs;

    "Streaming late subscription"_test = [](auto config) {
        constexpr std::string_view kGrc = R"(
blocks:
  - id: CountSource<float32>
    parameters:
      name: count
      n_samples: 0
      sample_rate: 8
      signal_unit: "Unit_A"
      signal_quantity: "Quantity_A"
      signal_min: -2
      signal_max: 2
  - id: opendigitizer::DataSink<float32>
    parameters:
      name: test_sink
      signal_name: "Signal_A"
connections:
  - [count, 0, test_sink, 0]
)";
        TestApp                    test;
        std::atomic<std::size_t>   receivedCount = 0;

        test.setGrc(kGrc);
        test.expectDnsEntries({SignalType::Plain}, {"Signal_A"}, {"Unit_A"}, {"Quantity_A"}, {8.f}, config.toString());

        test.subscribeClient("/GnuRadio/Acquisition?channelNameFilter=Signal_A", [&receivedCount, &config](const auto& acq) {
            const auto samples = samplesForSignalIndex(acq.channelValues, 0);
            checkAcquisitionMeta(acq, 1UZ, samples.size(), {"Signal_A"}, {"Unit_A"}, {"Quantity_A"}, {-2.f}, {2.f}, config.toString());
            checkTimeAxis(acq, 8.f, config.toString());
            receivedCount = samples.size();
        });

        // ignore as it is the last step of the test
        waitUntil([&] { return receivedCount != 0; });
    } | kTestConfigs;

    "Streaming at a decimated sample rate"_test = [] {
        constexpr std::string_view kGrc = R"(
blocks:
  - id: CountSource<float32>
    parameters:
      name: count
      n_samples: 1000
      sample_rate: 1000
      signal_name: "Source_Name"
  - id: opendigitizer::DataSink<float32>
    parameters:
      name: test_sink
      signal_name: "Signal_A"
connections:
  - [count, 0, test_sink, 0]
)";
        TestApp                    test;

        std::vector<float>       receivedData;
        std::vector<float>       receivedErrors;
        std::atomic<std::size_t> receivedCount = 0;
        test.subscribeClient("/GnuRadio/Acquisition?channelNameFilter=Signal_A%40100Hz", [&receivedData, &receivedErrors, &receivedCount](const auto& acq) {
            const auto samples = samplesForSignalIndex(acq.channelValues, 0);
            const auto errors  = samplesForSignalIndex(acq.channelErrors, 0);
            checkAcquisitionMeta(acq, 1UZ, samples.size(), {"Signal_A@100Hz"}, {}, {}, {}, {}, "");
            checkTimeAxis(acq, 100.f, "");
            receivedData.insert(receivedData.end(), samples.begin(), samples.end());
            receivedErrors.insert(receivedErrors.end(), errors.begin(), errors.end());
            receivedCount = receivedData.size();
        });

        test.waitForNumSubscriptions(1UZ);
        test.setGrc(kGrc);
        waitUntil([&receivedCount] { return receivedCount >= 100UZ; });

        expect(eq(receivedData.size(), 100UZ)) << fatal;
        for (std::size_t i = 0UZ; i < receivedData.size(); i++) { // mean and spread of the input samples 10 i, …, 10 i + 9
            expect(eq(receivedData[i], 10.f * static_cast<float>(i) + 4.5f));
            expect(approx(receivedErrors[i], std::sqrt(8.25f), 1e-3f));
        }
    };

    "Streaming - clients of different channel lists each get all samples"_test = [] {
        constexpr std::string_view kGrc = R"(
blocks:
  - id: CountSource<float32>
    parameters:
      name: count
      n_samples: 100
  - id: opendigitizer::DataSink<float32>
    parameters:
      name: test_sink_a
      signal_name: "Signal_A"
  - id: opendigitizer::DataSink<float32>
    parameters:
      name: test_sink_b
      signal_name: "Signal_B"
connections:
  - [count, 0, test_sink_a, 0]
  - [count, 0, test_sink_b, 0]
)";
        TestApp                    test;

        std::atomic<std::size_t> receivedByA  = 0;
        std::atomic<std::size_t> receivedByAB = 0;
        test.subscribeClient("/GnuRadio/Acquisition?channelNameFilter=Signal_A", [&receivedByA](const auto& acq) { //
            receivedByA += samplesForSignalIndex(acq.channelValues, 0).size();
        });
        test.subscribeClient("/GnuRadio/Acquisition?channelNameFilter=Signal_A%2CSignal_B", [&receivedByAB](const auto& acq) { //
            receivedByAB += samplesForSignalIndex(acq.channelValues, 0).size();
        });

        test.waitForNumSubscriptions(2UZ);
        test.setGrc(kGrc);
        waitUntil([&receivedByA, &receivedByAB] { return receivedByA >= 100UZ && receivedByAB >= 200UZ; });

        expect(eq(receivedByA.load(), 100UZ));
        expect(eq(receivedByAB.load(), 200UZ)) << "100 samples of each signal";
    };

    "Flow graph management"_test = [] {
        constexpr std::string_view kGrc1 = R"(
blocks:
  - id: CountSource<float32>
    parameters:
      name: count_up
      n_samples: 100
      signal_unit: "Unit_Up"
      signal_quantity: "Quantity_Up"
      signal_min: 0
      signal_max: 99
  - id: opendigitizer::DataSink<float32>
    parameters:
      name: test_sink_up
      signal_name: "Signal_Up"
connections:
  - [count_up, 0, test_sink_up, 0]
)";
        constexpr std::string_view kGrc2 = R"(
blocks:
  - id: CountSource<float32>
    parameters:
      name: count_down
      n_samples: 100
      initial_value: 99
      direction: down
      signal_unit: "Unit_Down"
      signal_quantity: "Quantity_Down"
      signal_min: 0
      signal_max: 99
  - id: opendigitizer::DataSink<float32>
    parameters:
      name: test_sink_down
      signal_name: "Signal_Down"
connections:
  - [count_down, 0, test_sink_down, 0]
)";

        TestApp test;

        constexpr std::size_t    kExpectedSamples = 100;
        const std::vector<float> expectedUpData   = getIota(kExpectedSamples);
        auto                     expectedDownData = expectedUpData;
        std::reverse(expectedDownData.begin(), expectedDownData.end());

        std::vector<float>       receivedUpData;
        std::atomic<std::size_t> receivedUpCount = 0;

        test.subscribeClient("/GnuRadio/Acquisition?channelNameFilter=Signal_Up", [&receivedUpData, &receivedUpCount](const auto& acq) {
            const auto samples = samplesForSignalIndex(acq.channelValues, 0);
            checkAcquisitionMeta(acq, 1UZ, samples.size(), {"Signal_Up"}, {"Unit_Up"}, {"Quantity_Up"}, {0.f}, {99.f}, "");
            receivedUpData.insert(receivedUpData.end(), samples.begin(), samples.end());
            receivedUpCount = receivedUpData.size();
        });

        std::vector<float>       receivedDownData;
        std::atomic<std::size_t> receivedDownCount = 0;
        test.subscribeClient("/GnuRadio/Acquisition?channelNameFilter=Signal_Down", [&receivedDownData, &receivedDownCount](const auto& acq) {
            const auto samples = samplesForSignalIndex(acq.channelValues, 0);
            checkAcquisitionMeta(acq, 1UZ, samples.size(), {"Signal_Down"}, {"Unit_Down"}, {"Quantity_Down"}, {0.f}, {99.f}, "");
            receivedDownData.insert(receivedDownData.end(), samples.begin(), samples.end());
            receivedDownCount = receivedDownData.size();
        });

        test.waitForNumSubscriptions(2UZ);
        test.setGrc(kGrc1);
        waitUntil([&] { return receivedUpCount >= kExpectedSamples; });
        test.setGrc(kGrc2);
        waitUntil([&] { return receivedDownCount >= kExpectedSamples; });

        expect(eq(receivedUpData.size(), kExpectedSamples));
        expect(eq(receivedUpData, expectedUpData));
        expect(eq(receivedDownData.size(), kExpectedSamples));
        expect(eq(receivedDownData, expectedDownData));
    };

    "Flow graph management non-terminating graphs"_test = [] {
        constexpr std::string_view kGrc1 = R"(
blocks:
  - id: ForeverSource<float32>
    parameters:
      name: source1
  - id: opendigitizer::DataSink<float32>
    parameters:
      name: test_sink1
      signal_name: "Signal_A"
      signal_unit: "Unit_A"
      signal_quantity: "Quantity_A"
      sample_rate: 1234
connections:
  - [source1, 0, test_sink1, 0]
)";
        constexpr std::string_view kGrc2 = R"(
blocks:
  - id: ForeverSource<float32>
    parameters:
      name: source2
  - id: opendigitizer::DataSink<float32>
    parameters:
      name: test_sink2
      signal_name: "Signal_B"
      signal_unit: "Unit_B"
      signal_quantity: "Quantity_B"
      sample_rate: 123456
connections:
  - [source2, 0, test_sink2, 0]
)";

        TestApp test;

        std::atomic<std::size_t> receivedCount1 = 0;
        test.subscribeClient("/GnuRadio/Acquisition?channelNameFilter=Signal_A", [&receivedCount1](const auto& acq) {
            const auto samples = samplesForSignalIndex(acq.channelValues, 0);
            checkAcquisitionMeta(acq, 1UZ, samples.size(), {"Signal_A"}, {"Unit_A"}, {"Quantity_A"}, {}, {}, "");
            receivedCount1 += samples.size();
        });

        std::atomic<std::size_t> receivedCount2 = 0;
        test.subscribeClient("/GnuRadio/Acquisition?channelNameFilter=Signal_B", [&receivedCount2](const auto& acq) {
            const auto samples = samplesForSignalIndex(acq.channelValues, 0);
            checkAcquisitionMeta(acq, 1UZ, samples.size(), {"Signal_B"}, {"Unit_B"}, {"Quantity_B"}, {}, {}, "");
            receivedCount2 += samples.size();
        });

        constexpr auto kExpectedSamples = 50000UZ;
        test.waitForNumSubscriptions(2UZ);
        test.setGrc(kGrc1);
        waitUntil([&] { return receivedCount1 >= kExpectedSamples; });
        test.expectDnsEntries({SignalType::Plain}, {"Signal_A"}, {"Unit_A"}, {"Quantity_A"}, {1234.f}, "");

        test.setGrc(kGrc2);
        waitUntil([&] { return receivedCount2 >= kExpectedSamples; });
        test.expectDnsEntries({SignalType::Plain}, {"Signal_B"}, {"Unit_B"}, {"Quantity_B"}, {123456.f}, "");
    };

    "Streaming - unsubscribed poller is released"_test = [] {
        constexpr std::string_view kGrc  = R"(
blocks:
  - id: ForeverSource<float32>
    parameters:
      name: source
  - id: opendigitizer::DataSink<float32>
    parameters:
      name: test_sink_a
      signal_name: "Signal_A"
  - id: opendigitizer::DataSink<float32>
    parameters:
      name: test_sink_b
      signal_name: "Signal_B"
connections:
  - [source, 0, test_sink_a, 0]
  - [source, 0, test_sink_b, 0]
)";
        constexpr std::string_view kUriB = "/GnuRadio/Acquisition?channelNameFilter=Signal_B";

        TestApp test;

        std::atomic<std::size_t> receivedCountA = 0;
        test.subscribeClient("/GnuRadio/Acquisition?channelNameFilter=Signal_A", [&receivedCountA](const auto& acq) { receivedCountA += samplesForSignalIndex(acq.channelValues, 0).size(); });
        std::atomic<std::size_t> receivedCountB = 0;
        test.subscribeClient(kUriB, [&receivedCountB](const auto& acq) { receivedCountB += samplesForSignalIndex(acq.channelValues, 0).size(); });

        test.waitForNumSubscriptions(2UZ);
        test.setGrc(kGrc);
        waitUntil([&] { return receivedCountB != 0UZ; });

        test.client.unsubscribe(URI(std::format("{}{}", TestApp::kMdsHost, kUriB)));
        waitUntil([&test] { return test.acqWorker.activeSubscriptions().size() <= 1UZ; });

        constexpr std::size_t kMoreThanBuffered  = 10UZ * opendigitizer::detail::data_sink_buffer_size;
        const std::size_t     countAtUnsubscribe = receivedCountA;
        // the unread Signal_B poller must not stall the shared source
        waitUntil([&] { return receivedCountA >= countAtUnsubscribe + kMoreThanBuffered; });
    };

    "Trigger - tightly packed tags"_test = [] {
        constexpr std::string_view kGrc = R"(
blocks:
  - id: CountSource<float32>
    parameters:
      name: count
      n_samples: 100
      timing_tags: !!str
        - 40,notatrigger
        - 50,hello
        - 60,ignoreme
  - id: opendigitizer::DataSink<float32>
    parameters:
      name: test_sink
      signal_name: "Signal_A"
      signal_unit: "Unit_A"
      signal_quantity: "Quantity_A"
connections:
  - [count, 0, test_sink, 0]
)";

        TestApp test;

        std::vector<float>       receivedData;
        std::atomic<std::size_t> receivedCount = 0;

        test.subscribeClient("/GnuRadio/Acquisition?channelNameFilter=Signal_A&acquisitionModeFilter=triggered&triggerNameFilter=hello&preSamples=5&postSamples=15", [&receivedData, &receivedCount](const auto& acq) {
            expect(eq(acq.refTriggerName.value(), "hello"sv));
            const auto samples = samplesForSignalIndex(acq.channelValues, 0);
            checkAcquisitionMeta(acq, 1UZ, samples.size(), {"Signal_A"}, {"Unit_A"}, {"Quantity_A"}, {}, {}, "");
            receivedData.insert(receivedData.end(), samples.begin(), samples.end());
            receivedCount = receivedData.size();
        });

        test.waitForNumSubscriptions(1UZ);
        test.setGrc(kGrc);
        waitUntil([&] { return receivedCount >= 20; });

        expect(eq(receivedData, getIota(20, 45)));
    };

    "Trigger - sparse tags"_test = [] {
        // Tests that tags detection and offsets work when the tag data is spread among multiple threads
        constexpr std::string_view kGrc = R"(
blocks:
  - id: CountSource<float32>
    parameters:
      name: count
      n_samples: 10000000
      timing_tags: !!str
        - 1000,notatrigger
        - 800000,hello
        - 900000,ignoreme
  - id: opendigitizer::DataSink<float32>
    parameters:
      name: test_sink
      signal_name: "Signal_A"
      signal_unit: "Unit_A"
      signal_quantity: "Quantity_A"
connections:
  - [count, 0, test_sink, 0]
)";

        TestApp test;

        std::vector<float>       receivedData;
        std::atomic<std::size_t> receivedCount = 0;

        test.subscribeClient("/GnuRadio/Acquisition?channelNameFilter=Signal_A&acquisitionModeFilter=triggered&triggerNameFilter=hello&preSamples=5&postSamples=15", [&receivedData, &receivedCount](const auto& acq) {
            expect(eq(acq.refTriggerName.value(), "hello"sv));
            const auto samples = samplesForSignalIndex(acq.channelValues, 0);
            checkAcquisitionMeta(acq, 1UZ, samples.size(), {"Signal_A"}, {"Unit_A"}, {"Quantity_A"}, {}, {}, "");
            receivedData.insert(receivedData.end(), samples.begin(), samples.end());
            receivedCount = receivedData.size();
        });

        test.waitForNumSubscriptions(1UZ);
        test.setGrc(kGrc);
        waitUntil([&] { return receivedCount >= 20; });

        expect(eq(receivedData, getIota(20, 799995)));
    };

    "Trigger - an invalid subscription gets an error and does not disturb the others"_test = [](std::string_view invalidParameters) {
        constexpr std::string_view kGrc       = R"(
blocks:
  - id: CountSource<float32>
    parameters:
      name: count
      n_samples: 100
      timing_tags: !!str
        - 20,hello
        - 60,hello
  - id: opendigitizer::DataSink<float32>
    parameters:
      name: test_sink
      signal_name: "Signal_A"
connections:
  - [count, 0, test_sink, 0]
)";
        constexpr std::string_view kTriggered = "/GnuRadio/Acquisition?channelNameFilter=Signal_A&acquisitionModeFilter=triggered&postSamples=15";

        TestApp test;

        std::atomic<bool>        receivedError = false;
        std::vector<std::string> errors;
        std::size_t              nSamples = 0UZ;
        test.subscribeClient(std::format("{}&{}", kTriggered, invalidParameters), [&receivedError, &errors, &nSamples](const auto& acq) {
            if (!receivedError) {
                errors        = acq.acqErrors.value();
                nSamples      = acq.channelValues.elements().size();
                receivedError = true;
            }
        });
        std::vector<float>       receivedData;
        std::atomic<std::size_t> receivedCount = 0;
        test.subscribeClient(std::format("{}&triggerNameFilter=hello&preSamples=5", kTriggered), [&receivedData, &receivedCount](const auto& acq) {
            const auto samples = samplesForSignalIndex(acq.channelValues, 0);
            receivedData.insert(receivedData.end(), samples.begin(), samples.end());
            receivedCount = receivedData.size();
        });

        test.waitForNumSubscriptions(2UZ);
        test.setGrc(kGrc);
        waitUntil([&receivedError, &receivedCount] { return receivedError && receivedCount >= 40UZ; });

        expect(eq(errors.size(), 1UZ));
        expect(eq(nSamples, 0UZ)) << "an error instead of a capture";
        std::vector<float> expectedData = getIota(20UZ, 15.f);
        expectedData.append_range(getIota(20UZ, 55.f));
        expect(eq(receivedData, expectedData)) << "the other client gets the captures of both triggers";
    } | std::vector{"triggerNameFilter=hello&preSamples=-1"sv, "triggerNameFilter=%5Bhello&preSamples=5"sv};

    "Multiplexed"_test = [] {
        constexpr std::string_view kGrc = R"(
blocks:
  - id: CountSource<float32>
    parameters:
      name: count
      n_samples: 100000
      sample_rate: 10.0
      timing_tags: !!str
        - 30,CMD_BP_START/FAIR.SELECTOR.C=1:S=1:P=1
        - 50,CMD_BP_START/FAIR.SELECTOR.C=1:S=1:P=2
        - 70,CMD_BP_START/FAIR.SELECTOR.C=1:S=1:P=3
        - 80,CMD_BP_START/FAIR.SELECTOR.C=1:S=1:P=4
  - id: opendigitizer::DataSink<float32>
    parameters:
      name: test_sink
      signal_name: "Signal_A"
      signal_unit: "Unit_A"
      signal_quantity: "Quantity_A"
connections:
  - [count, 0, test_sink, 0]
)";
        TestApp                    test;

        std::vector<float>       receivedData;
        std::atomic<std::size_t> receivedCount = 0;

        // filter "[CMD_BP_START/FAIR.SELECTOR.C=1:S=1:P=2, CMD_BP_START/FAIR.SELECTOR.C=1:S=1:P=3]" => samples [50..69]
        test.subscribeClient("/GnuRadio/Acquisition?channelNameFilter=Signal_A&acquisitionModeFilter=multiplexed&triggerNameFilter=%5BCMD_BP_START%2FFAIR.SELECTOR.C%3D1%3AS%3D1%3AP%3D2%2C%20CMD_BP_START%2FFAIR.SELECTOR.C%3D1%3AS%3D1%3AP%3D3%5D", [&receivedData, &receivedCount](const auto& acq) {
            expect(eq(acq.refTriggerName.value(), "CMD_BP_START/FAIR.SELECTOR.C=1:S=1:P=2"sv));
            const auto samples = samplesForSignalIndex(acq.channelValues, 0);
            receivedData.insert(receivedData.end(), samples.begin(), samples.end());
            receivedCount = receivedData.size();
        });

        test.waitForNumSubscriptions(1UZ);
        test.setGrc(kGrc);
        waitUntil([&] { return receivedCount >= 20; });

        expect(eq(receivedData, getIota(20, 50)));

        test.expectDnsEntries({SignalType::Plain}, {"Signal_A"}, {"Unit_A"}, {"Quantity_A"}, {10.f}, "");
    };

    "Full cycle - every start event begins a cycle"_test = [] {
        using enum gr::trigger::MatchResult;
        using opendigitizer::gnuradio::detail::Matcher;
        const auto compile = [](std::string_view triggerNameFilter) { //
            return Matcher{.filter = gr::trigger::BasicTriggerNameCtxMatcher::compile(triggerNameFilter).value(), .matchesRepeatedStart = true};
        };
        // the context of the stop event P=10 also contains the P=1 of the start event
        Matcher          untilStop    = compile("[CMD_BP_START/P=1, CMD_BP_START/P=10]");
        Matcher          untilStopEnd = compile("[CMD_BP_START/P=1, CMD_BP_START/^P=10]");
        gr::property_map matcherState;

        struct Event {
            int                      beamProcess;
            gr::trigger::MatchResult untilStop;
            gr::trigger::MatchResult untilStopEnd;
        };
        constexpr std::array kEvents{
            Event{1, Matching, Matching},
            Event{2, Ignore, Ignore},
            Event{10, NotMatching, Ignore},
            Event{1, Matching, Matching}, // directly after the stop event
            Event{1, Matching, Matching}, // without a stop event
            Event{10, NotMatching, Ignore},
            Event{3, Ignore, NotMatching},
        };
        for (const Event& event : kEvents) {
            const std::string      context = std::format("FAIR.SELECTOR.C=1:S=1:P={}", event.beamProcess);
            const gr::property_map tagMap{{gr::tag::kTriggerName, "CMD_BP_START"}, {gr::tag::kContext, context}};
            expect(untilStop("", gr::Tag{0UZ, tagMap}, matcherState) == event.untilStop) << context;
            expect(untilStopEnd("", gr::Tag{0UZ, tagMap}, matcherState) == event.untilStopEnd) << context;
        }
    };

    "Full cycle"_test = [] {
        constexpr std::string_view kGrc       = R"(
blocks:
  - id: CountSource<float32>
    parameters:
      name: count
      n_samples: 2400
      sample_rate: 10.0
      timing_tags: !!str
        - 100,INJ1
        - 150,INJ2
        - 200,INJ1
        - 300,CMD_GAP_START
        - 400,INJ1
        - 1100,INJ1
        - 1200,CMD_GAP_START
        - 1300,INJ1
        - 2000,CMD_GAP_START
        - 2100,INJ1
        - 2200,CMD_GAP_START
        - 2300,INJ1
  - id: opendigitizer::DataSink<float32>
    parameters:
      name: test_sink
      signal_name: "Signal_A"
connections:
  - [count, 0, test_sink, 0]
)";
        constexpr std::string_view kFullCycle = "/GnuRadio/Acquisition?channelNameFilter=Signal_A&acquisitionModeFilter=full_cycle" //
                                                "&triggerNameFilter=%5BINJ1%2CCMD_GAP_START%5D";                                    // [INJ1,CMD_GAP_START]

        TestApp test;

        std::vector<float>       firstValues;
        std::vector<std::size_t> sizes;
        std::vector<std::string> errors;
        std::vector<int64_t>     eventsOfFirstCycle;
        std::atomic<bool>        receivedLastCycle = false;
        test.subscribeClient(kFullCycle, [&](const auto& acq) {
            const auto samples = samplesForSignalIndex(acq.channelValues, 0);
            if (firstValues.empty()) {
                eventsOfFirstCycle = acq.triggerIndices.value();
            }
            firstValues.push_back(samples.front());
            sizes.push_back(samples.size());
            errors.append_range(acq.acqErrors.value());
            receivedLastCycle = samples.front() == 2300.f;
        });

        test.waitForNumSubscriptions(1UZ);
        test.setGrc(kGrc);
        waitUntil([&receivedLastCycle] { return receivedLastCycle.load(); });

        // the time limit of 60 s is 600 samples
        expect(eq(firstValues, std::vector{100.f, 200.f, 400.f, 1100.f, 1300.f, 2100.f, 2300.f})) << "every INJ1 starts a cycle";
        expect(eq(sizes, std::vector{100UZ, 100UZ, 600UZ, 100UZ, 600UZ, 100UZ, 100UZ})) << "the late stop at 2000 closes nothing";
        expect(eq(eventsOfFirstCycle, std::vector<int64_t>{0, 50, 100})) << "INJ1, INJ2 and the INJ1 of the next cycle";
        const std::string timeout = "capture of 'Signal_A' is incomplete: timeout";
        const std::string stopped = "capture of 'Signal_A' is incomplete: stopped";
        expect(eq(errors, std::vector{timeout, timeout, stopped}));
    };

    "Snapshot"_test = [] {
        constexpr std::string_view kGrc = R"(
blocks:
  - id: CountSource<float32>
    parameters:
      name: count
      n_samples: 100000
      sample_rate: 10
      signal_unit: "Unit_A"
      signal_quantity: "Quantity_A"
      signal_min: -42
      signal_max: 42
      timing_tags: !!str
        - 40,hello
        - 50,shoot
        - 60,world
  - id: opendigitizer::DataSink<float32>
    parameters:
      name: test_sink
      signal_name: "Signal_A"
connections:
  - [count, 0, test_sink, 0]
)";
        TestApp                    test;

        std::vector<float>       receivedData;
        std::atomic<std::size_t> receivedCount = 0;

        test.subscribeClient("/GnuRadio/Acquisition?channelNameFilter=Signal_A&acquisitionModeFilter=snapshot&triggerNameFilter=shoot&snapshotDelay=3000000000", [&receivedData, &receivedCount](const auto& acq) {
            expect(eq(acq.refTriggerName.value(), "shoot"s));
            const auto samples = samplesForSignalIndex(acq.channelValues, 0);
            checkAcquisitionMeta(acq, 1UZ, samples.size(), {"Signal_A"}, {"Unit_A"}, {"Quantity_A"}, {-42.f}, {42.f}, "");
            receivedData.insert(receivedData.end(), samples.begin(), samples.end());
            receivedCount = receivedData.size();
        });

        test.waitForNumSubscriptions(1UZ);
        test.setGrc(kGrc);
        waitUntil([&] { return receivedCount != 0; });

        // trigger + delay * sample_rate = 50 + 3 * 10 = 80
        expect(eq(receivedData, std::vector{80.f}));

        test.expectDnsEntries({SignalType::Plain}, {"Signal_A"}, {"Unit_A"}, {"Quantity_A"}, {10.f}, "");
    };

    "DataSet FFT"_test = [](auto config) {
        constexpr std::string_view kGrc = R"(
blocks:
  - id: CountSource<float32>
    parameters:
      name: count
      n_samples: 100000
      signal_name: test signal
      signal_unit: test unit
  - id: gr::blocks::fft::FFT<float32, gr::DataSet<float32>>
    parameters:
      name: fft
      fft_size: 1024
  - id: opendigitizer::DataSetSink<float32>
    parameters:
      name: test_sink
      signal_name: FFTTestSignal
connections:
  - [count, 0, fft, 0]
  - [fft, 0, test_sink, 0]
)";
        TestApp                    test;
        test.config = config;

        std::atomic<std::size_t> receivedCount = 0;

        test.subscribeClient("/GnuRadio/Acquisition?channelNameFilter=FFTTestSignal&acquisitionModeFilter=dataset", [&receivedCount, &config](const auto& acq) {
            checkAcquisitionMeta(acq, 4UZ, 513UZ, {"Magnitude(test signal)", "Phase(test signal)", "Re(FFT(test signal))", "Im(FFT(test signal))"}, {"test unit/√Hz", "rad", "Retest unit", "Imtest unit"}, //
                {"Magnitude(FFT)", "Phase(FFT)", "Re(FFT)", "Im(FFT)"}, {}, {}, config.toString());
            receivedCount++;
        });

        test.waitForNumSubscriptions(1UZ);
        test.setGrc(kGrc);
        waitUntil([&receivedCount] { return receivedCount >= 97UZ; });
        expect(eq(receivedCount.load(), 97UZ)) << config.toString();

        test.expectDnsEntries({SignalType::DataSet}, {"FFTTestSignal"}, {}, {}, {}, config.toString()); // TODO: expect sample rate 1.0f once handled correctly
    } | kTestConfigs;

    "DataSet signal values"_test = [](auto config) {
        constexpr std::string_view kGrc = R"(
blocks:
  - id: CountSource<float32>
    parameters:
      name: count
      n_samples: 100
      timing_tags: !!str
        - 20,mytrigger
        - 50,mytrigger
        - 70,mytrigger
  - id: gr::basic::StreamToDataSet<float32>
    parameters:
      name: stream_to_dataset
      filter: "mytrigger"
      n_pre: 2
      n_post: 2
  - id: opendigitizer::DataSetSink<float32>
    parameters:
      name: test_sink
      signal_name: Signal_A
connections:
  - [count, 0, stream_to_dataset, 1]
  - [stream_to_dataset, 1, test_sink, 0]
)";
        std::vector<float>         receivedData;
        std::atomic<std::size_t>   receivedCount        = 0;
        std::atomic<std::size_t>   receivedDataSetCount = 0;
        TestApp                    test;
        test.config = config;
        test.subscribeClient("/GnuRadio/Acquisition?channelNameFilter=Signal_A&acquisitionModeFilter=dataset", [&receivedCount, &receivedData, &receivedDataSetCount, &config](const auto& acq) {
            checkAcquisitionMeta(acq, 1UZ, 4UZ, {}, {}, {}, {}, {}, config.toString());
            receivedCount++;

            const auto samples = samplesForSignalIndex(acq.channelValues, 0);
            receivedData.insert(receivedData.end(), samples.begin(), samples.end());
            receivedCount = receivedData.size();
            receivedDataSetCount++;
        });

        test.waitForNumSubscriptions(1UZ);
        test.setGrc(kGrc);
        waitUntil([&receivedCount] { return receivedCount >= 12UZ; });
        expect(eq(receivedCount.load(), 12UZ)) << config.toString();
        expect(eq(receivedDataSetCount.load(), 3UZ)) << config.toString();
        std::vector<float> expectedData = {18.f, 19.f, 20.f, 21.f, 48.f, 49.f, 50.f, 51.f, 68.f, 69.f, 70.f, 71.f};
        expect(eq(receivedData, expectedData)) << config.toString();
    } | kTestConfigs;

    "Flow graph handling - Unknown block"_test = [] {
        constexpr std::string_view kGrc = R"(
blocks:
  - id: UnknownBlock<float32>
    parameters:
      name: unknown
  - id: opendigitizer::DataSink<float32>
    parameters:
      name: test_sink
      signal_name: count
connections:
  - [unknown, 0, test_sink, 0]
)";

        TestApp test;

        std::atomic<bool> receivedReply = false;
        test.setGrc(kGrc, [&receivedReply](const auto& reply) {
            expect(eq(reply.data.asString(), std::string{}));
            expect(neq(reply.error, std::string{}));
            receivedReply = true;
        });

        waitUntil([&] { return receivedReply.load(); });
    };

    "Dynamic signal metadata"_test = [] {
        constexpr std::string_view kGrc              = R"(
blocks:
  - id: CountSource<float32>
    parameters:
      name: count_up
      n_samples: 0
      signal_min: -42
      signal_max: 42
  - id: CountSource<float32>
    parameters:
      name: count_down
      n_samples: 0
      direction: down
      signal_min: 0
      signal_max: 100
  - id: opendigitizer::DataSink<float32>
    parameters:
      name: test_sink_up
      signal_name: "Signal_A"
      signal_unit: "Unit_A"
      signal_quantity: "Quantity_A"
  - id: opendigitizer::DataSink<float32>
    parameters:
      name: test_sink_down
      signal_name: "Signal_B"
      signal_unit: "Unit_B"
      signal_quantity: "Quantity_B"
connections:
  - [count_up, 0, test_sink_up, 0]
  - [count_down, 0, test_sink_down, 0]
)";
        std::atomic<std::size_t>   receivedUpCount   = 0;
        std::atomic<std::size_t>   receivedDownCount = 0;
        TestApp                    test;

        auto hasExpectedDnsEntries = [&test] {
            auto entries = test.dnsEntries.getLastSignalEntries();
            if (entries.size() != 2) {
                return false;
            }

            std::ranges::sort(entries, {}, &SignalEntry::name);

            return entries[0].name == "Signal_A" && entries[0].unit == "Unit_A" && entries[0].quantity == "Quantity_A" && entries[0].signalMin == std::optional<float>{-42.f} && entries[0].signalMax == std::optional<float>{42.f} //
                   && entries[1].name == "Signal_B" && entries[1].unit == "Unit_B" && entries[1].quantity == "Quantity_B" && entries[1].signalMin == std::optional<float>{0.f} && entries[1].signalMax == std::optional<float>{100.f};
        };

        test.setGrc(kGrc);
        waitUntil([&] { return hasExpectedDnsEntries(); });

        test.subscribeClient("/GnuRadio/Acquisition?channelNameFilter=Signal_A", [&receivedUpCount](const Acquisition& acq) {
            const auto nSamples = samplesForSignalIndex(acq.channelValues, 0).size();
            checkAcquisitionMeta(acq, 1UZ, nSamples, {"Signal_A"}, {"Unit_A"}, {"Quantity_A"}, {-42.f}, {42.f}, "");
            receivedUpCount += nSamples;
        });
        // TODO: second client always uses `mds`: RestClientNative cannot hold multiple subscriptions per client instance
        test.subscribeClient("/GnuRadio/Acquisition?channelNameFilter=Signal_B", [&receivedDownCount](const Acquisition& acq) {
            const auto nSamples = samplesForSignalIndex(acq.channelValues, 0).size();
            checkAcquisitionMeta(acq, 1UZ, nSamples, {"Signal_B"}, {"Unit_B"}, {"Quantity_B"}, {0.f}, {100.f}, "");
            receivedDownCount += nSamples;
        });
        waitUntil([&] { return receivedUpCount != 0 && receivedDownCount != 0; });

        expect(receivedUpCount > 0);
        expect(receivedDownCount > 0);

        checkDnsEntries(test.dnsEntries.getLastSignalEntries(), {SignalType::Plain, SignalType::Plain}, {"Signal_A", "Signal_B"}, {"Unit_A", "Unit_B"}, {"Quantity_A", "Quantity_B"}, {}, "");
    };

    "Streaming timestamp fallback"_test = [] {
        constexpr std::int64_t kEpoch = 1'800'000'000'000'000'123LL;
        StreamingPollerEntry   entry(nullptr);
        entry.sampleRate   = 1'000.f;
        const auto process = [&entry](std::size_t chunkSampleCount, std::span<const gr::Tag> tags = {}) {
            Acquisition acq;
            entry.updateTimestamp(acq, tags, chunkSampleCount);
            return acq;
        };

        checkStreamingTimestamp(process(2UZ), 0LL, "NO_REF_TRIGGER");
        const auto invalidTrigger = gr::property_map{{gr::tag::kTriggerName, "invalid"}, {gr::tag::kTriggerTime, "invalid"}};
        const auto firstTrigger   = makeStreamingTriggerTagMap(kEpoch + 1'000'000LL);
        const auto laterTrigger   = makeStreamingTriggerTagMap(kEpoch + 20'000'000LL, "later trigger");
        checkStreamingTimestamp(process(3UZ, std::array{gr::Tag{0UZ, invalidTrigger}, gr::Tag{1UZ, firstTrigger}, gr::Tag{2UZ, laterTrigger}}), kEpoch);
        checkStreamingTimestamp(process(2UZ), kEpoch + 3'000'000LL);
        checkStreamingTimestamp(process(1UZ), kEpoch + 5'000'000LL);
        checkStreamingTimestamp(process(2UZ, std::array{gr::Tag{1UZ, makeStreamingTriggerTagMap(kEpoch + 101'000'000LL, "new trigger")}}), kEpoch + 100'000'000LL, "new trigger");
        checkStreamingTimestamp(process(1UZ), kEpoch + 102'000'000LL, "new trigger");
    };

    "Streaming timestamp validation"_test = [] {
        StreamingPollerEntry entry(nullptr);
        const auto           process = [&entry](std::size_t chunkSampleCount, std::span<const gr::Tag> tags = {}) {
            Acquisition acq;
            entry.updateTimestamp(acq, tags, chunkSampleCount);
            return acq;
        };
        const auto trigger = makeStreamingTriggerTagMap(10'000'000'000);
        checkStreamingTimestamp(process(1UZ, std::array{gr::Tag{0UZ, trigger}}), 0LL, "NO_REF_TRIGGER");
        entry.sampleRate = 0.f;
        checkStreamingTimestamp(process(1UZ, std::array{gr::Tag{0UZ, trigger}}), 0LL, "NO_REF_TRIGGER");
        entry.sampleRate = 1'000.f;
        checkStreamingTimestamp(process(1UZ, std::array{gr::Tag{0UZ, trigger}}), 10'000'000'000LL);

        entry.sampleRate = 2'000.f;
        checkStreamingTimestamp(process(1UZ), 0LL, "NO_REF_TRIGGER");
        entry.sampleRate = 1'000.f;
        checkStreamingTimestamp(process(1UZ), 0LL, "NO_REF_TRIGGER");
        entry.sampleRate = 2'000.f;
        checkStreamingTimestamp(process(1UZ, std::array{gr::Tag{0UZ, trigger}}), 10'000'000'000LL);
        checkStreamingTimestamp(process(1UZ), 10'000'500'000LL);

        entry.sampleRate.reset();
        checkStreamingTimestamp(process(1UZ), 0LL, "NO_REF_TRIGGER");
        entry.sampleRate = 2'000.f;
        checkStreamingTimestamp(process(1UZ), 0LL, "NO_REF_TRIGGER");

        const auto limit = makeStreamingTriggerTagMap(std::numeric_limits<std::int64_t>::max());
        checkStreamingTimestamp(process(1UZ, std::array{gr::Tag{0UZ, limit}}), std::numeric_limits<std::int64_t>::max());
        checkStreamingTimestamp(process(1UZ), 0LL, "NO_REF_TRIGGER");
    };

    "Timing event state"_test = [] {
        TimingEventState state;

        const auto apply = [&state] {
            Acquisition acq;
            state.applyToReply(acq);
            return acq;
        };

        const auto bpStartTagMap = makeFairTimingTagMap(1000, TimingEventState::kCmdBpStartEventNumber, 11, 22, 33, 44);
        state.updateFromTags(std::array{gr::Tag{0, bpStartTagMap}});
        auto acq = apply();
        expect(eq(acq.chainIndex.value(), 11));
        expect(eq(acq.sequenceIndex.value(), 22));
        expect(eq(acq.processIndex.value(), 33));
        expect(eq(acq.timingGroupID.value(), 44));
        expect(eq(acq.eventNumber.value(), TimingEventState::kCmdBpStartEventNumber));
        expect(eq(acq.acquisitionStamp.value(), 1000LL));
        expect(eq(acq.eventStamp.value(), 1000LL));
        expect(eq(acq.chainStartStamp.value(), 1000LL));
        expect(eq(acq.sequenceStartStamp.value(), 1000LL));
        expect(eq(acq.processStartStamp.value(), 1000LL));

        const auto eventTagMap = makeFairTimingTagMap(1100, 777);
        state.updateFromTags(std::array{gr::Tag{0, eventTagMap}});
        acq = apply();
        expect(eq(acq.chainIndex.value(), 11));
        expect(eq(acq.sequenceIndex.value(), 22));
        expect(eq(acq.processIndex.value(), 33));
        expect(eq(acq.timingGroupID.value(), 44));
        expect(eq(acq.eventNumber.value(), 777));
        expect(eq(acq.acquisitionStamp.value(), 1100LL));
        expect(eq(acq.eventStamp.value(), 1100LL));
        expect(eq(acq.chainStartStamp.value(), 1000LL));
        expect(eq(acq.sequenceStartStamp.value(), 1000LL));
        expect(eq(acq.processStartStamp.value(), 1000LL));

        const auto nextBpStartTagMap = makeFairTimingTagMap(1200, TimingEventState::kCmdBpStartEventNumber, 11, 22, 34, 44);
        state.updateFromTags(std::array{gr::Tag{0, nextBpStartTagMap}});
        acq = apply();
        expect(eq(acq.chainIndex.value(), 11));
        expect(eq(acq.sequenceIndex.value(), 22));
        expect(eq(acq.processIndex.value(), 34));
        expect(eq(acq.timingGroupID.value(), 44));
        expect(eq(acq.eventNumber.value(), TimingEventState::kCmdBpStartEventNumber));
        expect(eq(acq.acquisitionStamp.value(), 1200LL));
        expect(eq(acq.eventStamp.value(), 1200LL));
        expect(eq(acq.chainStartStamp.value(), 1000LL));
        expect(eq(acq.sequenceStartStamp.value(), 1000LL));
        expect(eq(acq.processStartStamp.value(), 1200LL));
    };
};

int main() { return boost::ut::cfg<boost::ut::override>.run(); }
