#ifndef OPENDIGITIZER_IMGUI_NODE_EDITOR_WRAPPER_HPP
#define OPENDIGITIZER_IMGUI_NODE_EDITOR_WRAPPER_HPP

#include "Imw.hpp"

#include <imgui_node_editor.h>

namespace ax::NodeEditor::Detail {
struct EditorContext;
} // namespace ax::NodeEditor::Detail

namespace gr::od::imw {
namespace node_editor {
using Editor        = stdex::c_resource<void, &ax::NodeEditor::Begin, &ax::NodeEditor::End, true>;
using Creation      = stdex::c_resource<bool, &ax::NodeEditor::BeginCreate, &ax::NodeEditor::EndCreate, true>;
using Node          = stdex::c_resource<void, &ax::NodeEditor::BeginNode, &ax::NodeEditor::EndNode, true>;
using StyleFloatVar = stdex::c_resource<void, static_cast<void (*)(ax::NodeEditor::StyleVar, float)>(ax::NodeEditor::PushStyleVar), +detail::singlePop<ax::NodeEditor::PopStyleVar>(), true>;
using StyleVec4Var  = stdex::c_resource<void, static_cast<void (*)(ax::NodeEditor::StyleVar, const ImVec4&)>(ax::NodeEditor::PushStyleVar), +detail::singlePop<ax::NodeEditor::PopStyleVar>(), true>;
using StyleColor    = stdex::c_resource<void, static_cast<void (*)(ax::NodeEditor::StyleColor, const ImVec4&)>(ax::NodeEditor::PushStyleColor), +detail::singlePop<ax::NodeEditor::PopStyleColor>(), true>;

[[nodiscard]] inline ax::NodeEditor::Detail::EditorContext* toEditorContextInternal(ax::NodeEditor::EditorContext* editor) { return reinterpret_cast<ax::NodeEditor::Detail::EditorContext*>(editor); }
} // namespace node_editor

} // namespace gr::od::imw

#endif // OPENDIGITIZER_IMGUI_NODE_EDITOR_WRAPPER_HPP
