#ifndef OPENDIGITIZER_UI_COMPONENTS_NEW_BLOCK_SELECTOR_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_NEW_BLOCK_SELECTOR_HPP_

#include <imgui.h>

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>

namespace gr::od {

struct FilteredListState {
    std::optional<std::string> selected;
    std::string                filterString;
    bool                       filterInputReclaimFocus = false;
};

struct NewBlockSelector {
    using TypeParametrizationsMap = std::map<std::string, std::set<std::string>>;

    TypeParametrizationsMap data;

    std::string _windowName = "New Block";

    int         _lastDrawnFrame = -1;
    std::string _blockFilter;
    std::string _currentlySelectedType;
    std::string _previouslySelectedType;
    std::string _selectedTypeParametrizationListName;

    std::map<std::string, FilteredListState, std::less<>> _parametrizationLists;

    std::function<void(std::string)> _onTypeSelected;

    void drawNamespaceTree(const TypeParametrizationsMap& types, const ImVec2& size);

    /// the type tree and the parametrizations of the selected type, filling the available space
    /// @returns the selected type with its parametrization, if both are selected
    [[nodiscard]] std::optional<std::string> drawContentsAndReturnSelectedType(const TypeParametrizationsMap& types);

    /// onTypeSelected is invoked with the chosen type when the user confirms with OK
    void open(std::function<void(std::string)> onTypeSelected) {
        _onTypeSelected = std::move(onTypeSelected);
        assert(_onTypeSelected);
        ImGui::OpenPopup(_windowName.c_str());
    }
    /// the popup opened by open(), choosing from `data`, with Ok/Cancel buttons
    void draw();
};
} // namespace gr::od

#endif
