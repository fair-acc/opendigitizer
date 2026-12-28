#ifndef OPENDIGITIZER_UI_COMPONENTS_NEW_BLOCK_SELECTOR_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_NEW_BLOCK_SELECTOR_HPP_

#include <imgui.h>

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace gr::od {

struct FilteredListState {
    std::optional<std::string> selected;
    std::string                filterString;
    bool                       filterInputReclaimFocus = false;
};

struct NewBlockSelector {
    std::map<std::string, std::set<std::string>> data;
    std::vector<std::string>                     recentTypes; // chosen in this session, most recent first

    std::string _windowName = "New Block";

    bool        _wasOpenLastFrame = false;
    bool        _isOpenRequested  = false;
    std::string _blockFilter;
    std::string _currentlySelectedType;
    std::string _previouslySelectedType;
    std::string _selectedTypeParametrizationListName;

    std::map<std::string, FilteredListState, std::less<>> _parametrizationLists;

    std::function<void(std::string)> _onTypeSelected;

    void drawNamespaceTree(const ImVec2& size);

    /// onTypeSelected is invoked with the chosen type when the user confirms with OK
    void open(std::function<void(std::string)> onTypeSelected) {
        _onTypeSelected = std::move(onTypeSelected);
        assert(_onTypeSelected);
        _blockFilter.clear();    // a filter typed for other offered types could hide all of these
        _isOpenRequested = true; // opened where draw() runs: a popup is found by the ID stack it was opened in
    }
    void draw();
};
} // namespace gr::od

#endif
