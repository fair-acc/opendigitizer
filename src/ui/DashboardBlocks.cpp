#include "DashboardBlocks.hpp"

#include <gnuradio-4.0/GrAudioBlocks.hpp>

#include <imgui.h>
#include <implot.h>
#include <implot3d.h>

#include "LogHistory.hpp"
#include "blocks/AntennaArray.hpp"
#include "blocks/CellAveragingCfar.hpp"
#include "blocks/DataSetExpression.hpp"
#include "blocks/DataSetSource.hpp"
#include "blocks/Frames.hpp"
#include "blocks/HeartbeatSource.hpp"
#include "blocks/ImControlCamera.hpp"
#include "blocks/ImControlChoice.hpp"
#include "blocks/ImControlColor.hpp"
#include "blocks/ImControlDevice.hpp"
#include "blocks/ImControlNumber.hpp"
#include "blocks/ImControlText.hpp"
#include "blocks/ImControlToggle.hpp"
#include "blocks/ImControlTrigger.hpp"
#include "blocks/ImControlValue.hpp"
#include "blocks/ImPropertyReadout.hpp"
#include "blocks/PianoControl.hpp"
#include "blocks/PpgSource.hpp"
#include "blocks/PulsarSource.hpp"
#include "blocks/QrsDetector.hpp"
#include "blocks/RichardsonLucyStep.hpp"
#include "blocks/SchedulerStateIndicator.hpp"
#include "blocks/SourceChooser.hpp"
#include "charts/Charts.hpp"
#include "components/ImGuiNotify.hpp"
#include "components/SignalColours.hpp"
#include "components/TunerView.hpp"

namespace gr::od {

void registerDashboardBlocks(gr::BlockRegistry& blockRegistry) {
    using namespace charts;
    registerChart<XYChart>(blockRegistry);
    registerChart<YYChart>(blockRegistry);
    registerChart<SpectrumPlot>(blockRegistry);
    registerChart<SpectrumView>(blockRegistry);
    registerChart<SpectrumDensity>(blockRegistry);
    registerChart<WaterfallPlot>(blockRegistry);
    registerChart<SurfacePlot>(blockRegistry);
    registerChart<ImageChart>(blockRegistry);
    registerChart<TensorRowsChart>(blockRegistry);
    registerChart<LocalisationChart>(blockRegistry);
    registerChart<TunerView>(blockRegistry);
    registerChart<TextChart>(blockRegistry);
    registerVideoBlocks(blockRegistry);
    registerLocalisationBlocks(blockRegistry);
    registerSinkBlocks(blockRegistry);
    registerFrameSinkBlocks(blockRegistry);
    registerWithIdPrefix<ImControlNumber>(blockRegistry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImControlToggle>(blockRegistry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImControlTrigger>(blockRegistry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImControlText>(blockRegistry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImControlValue, float, double>(blockRegistry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<ImControlCamera>(blockRegistry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImControlDevice>(blockRegistry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImControlChoice>(blockRegistry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImControlColor>(blockRegistry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImPropertyReadout>(blockRegistry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<SchedulerStateIndicator>(blockRegistry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<PianoControl>(blockRegistry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<DataSetSource, float>(blockRegistry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<DataSetExpression, float>(blockRegistry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<RichardsonLucyStep, float>(blockRegistry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<HeartbeatSource>(blockRegistry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<QrsDetector>(blockRegistry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<CellAveragingCfar, float>(blockRegistry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<SourceChooser, float>(blockRegistry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<AntennaArray>(blockRegistry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<Frames, float>(blockRegistry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<PpgSource>(blockRegistry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<PulsarSource>(blockRegistry, kOpendigitizerIdPrefix);
    registerSignalBlocks(blockRegistry);
    gr::blocklib::initGrAudioBlocks(blockRegistry);
}

void applyThemeMode(theme::Mode themeMode) {
    LookAndFeel::mutableInstance().themeMode = themeMode;
    LookAndFeel::mutableInstance().applyTheme();
}

void applyTheme(std::string_view themeName) {
    LookAndFeel::mutableInstance().themeName = std::string(themeName);
    LookAndFeel::mutableInstance().applyTheme();
}

void initialise(std::optional<theme::Mode> themeMode) {
    assert(ImGui::GetCurrentContext() != nullptr && "initialise() needs the host's ImGui context");
    if (ImPlot::GetCurrentContext() == nullptr) {
        ImPlot::CreateContext();
    }
    if (ImPlot3D::GetCurrentContext() == nullptr) {
        ImPlot3D::CreateContext();
    }
    if (LookAndFeel::instance().fontNormal() == nullptr) {
        LookAndFeel::mutableInstance().loadFonts();
    }
    std::ignore = SignalColours::instance();
    registerDashboardBlocks(gr::globalBlockRegistry());
    std::ignore = logHistory();
    if (themeMode) {
        applyThemeMode(*themeMode);
    }
}

} // namespace gr::od
