#ifndef OPENDIGITIZER_UI_COMPONENTS_BLOCK_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_BLOCK_HPP_

#include "../GraphModel.hpp"
#include "../common/Imw.hpp"
#include "MarkdownView.hpp"

#include <gnuradio-4.0/Value.hpp>

#include <chrono>
#include <functional>

namespace gr::od {
struct UiGraphBlock;
struct UiGraphModel;
} // namespace gr::od

namespace gr::od::components {

// an incoming connection to a property, from a UI control block
struct UiControlConnection {
    std::string controlUniqueName;
    std::string controlName;
    bool        allBlocks = false;
    // checkbox state, e.g. in the "Modify Connections" dialog
    bool keep = true;
};

struct ModifyUiConnectionsPopup {
    std::string                      blockUniqueName;
    std::string                      property;
    std::vector<UiControlConnection> connections;
    bool                             opened = false;

    /// returns false if the popup does not name an existing block, or it has been closed
    bool draw(UiGraphModel* graphModel);
};

/// removes the connection to `property` when exactly one UI control block names `block` specifically;
/// otherwise returns the popup in which the user picks the connections to remove
[[nodiscard]] std::optional<ModifyUiConnectionsPopup> unlinkUiControlledProperty(UiGraphBlock& block, const std::string& property);

struct JumpToControlPopup {
    std::string blockUniqueName;
    std::string property;
    bool        opened = false;

    /// returns false if the popup does not name an existing block, or it has been closed
    bool draw(UiGraphModel* graphModel, std::function<void(const std::string&)> focusBlockCallback);
};

struct BlockControlsPanelContext {
    enum class Mode { None, Insert, AddAndBranch };

    UiGraphModel* graphModel = nullptr;

    Mode mode = Mode::None;

    bool showNeighboursPreview = false;

    std::optional<std::string> editedContext;                  // the settings context the pane shows and edits, kept across blocks; nullopt: each block's active one
    std::string                contextsListedFor;              // the block whose contexts were asked for last
    double                     activeContextAskedSeconds = 0.; // on the ImGui::GetTime() clock

    std::chrono::time_point<std::chrono::system_clock> closeTime;

    std::optional<ModifyUiConnectionsPopup> modifyConnectionsDialog;
    std::optional<JumpToControlPopup>       jumpToControlPopup;

    std::function<void(const std::string& blockUniqueName)>               focusBlockRequest;
    std::function<std::vector<UiGraphBlock*>(const UiGraphBlock& member)> stackTwinsOf;            // the same block of each other tab of `member`'s branch, as its editor draws it
    std::function<void(const UiGraphBlock& block, std::string type)>      replaceBlock;            // as its editor does: links and the settings both types have kept
    bool                                                                  editsReachAlike = false; // a value, context or reset edited on a tab's block reaches its stackTwinsOf too; on when a lane's region is entered
    std::string                                                           editsReachAlikeSetFor;   // the name of the region the selection last entered, which a rebuild keeps
    MarkdownPane                                                          descriptionTooltip;      // of the block hovered last
    MarkdownPane                                                          pinnedDescription;       // in a popup of its own until a click outside; an empty source: none

    UiGraphBlock* selectedBlock() const;
    void          setSelectedBlock(UiGraphBlock* block, UiGraphModel* model);
    void          blockClicked(UiGraphBlock* block);
    void          close();
    void          resetTime();
};

/// a tooltip of the registered type and its description as Markdown, kept prepared in `pane`
void                blockDescriptionTooltip(const UiGraphBlock& block, MarkdownPane& pane);
void                describeAtItem(BlockControlsPanelContext& panelContext, const UiGraphBlock& block); // the item last submitted shows the description when hovered and pins it when clicked
void                blockControlsPanel(BlockControlsPanelContext& context, const ImVec2& pos, const ImVec2& frameSize);
[[nodiscard]] float blockControlsPanelRatio(const BlockControlsPanelContext& context, ImVec2 space, bool besideContent);
void                blockSettingsControls(BlockControlsPanelContext& context, UiGraphBlock* block, const ImVec2& size = {0.f, 0.f});

/// widgets editing a property of type string, bool, integer, float, enum or colour; monostate when unchanged
[[nodiscard]] gr::pmt::Value editBlockProperty(const char* label, const std::string& propertyName, const gr::pmt::Value& currentPropertyValue, const UiGraphBlock::SettingsMetaInformation& meta);

} // namespace gr::od::components

#endif
