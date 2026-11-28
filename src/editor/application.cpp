/**
 * @file application.cpp
 * @brief Implementation of the Application class, which manages the main loop,
 * window, and module loading for the editor.
 *
 * @author Created by NathanBezard
 * @date Created on 19-09-2026
 *
 * @author Last modified by mathys-f
 * @date Last modified on 15-11-2026
 */

#include "application.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>
#include <optional>
#include <source_location>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "project/file_dialogs.hpp"
#include "project/nebula_file.hpp"
#include "ui/connection_request.hpp"
#include "ui/graph_validation.hpp"
#include "ui/link_drop.hpp"
#include "ui/property_change.hpp"
#include "utils/logger.hpp"
#include "utils/palette.hpp"

namespace editor {

namespace {
constexpr int kDefaultWidth = 800;
constexpr int kDefaultHeight = 600;
constexpr float kNodeHalfWidth = 50.0F;
constexpr float kNodeHalfHeight = 25.0F;
constexpr int kLoadingTextPosition = 20;
constexpr int kLoadingTextSize = 20;
constexpr float kSpacing = 2.0F;
constexpr float kConnectionThickness = 2.0F;
constexpr float kSelectedConnectionThickness = 3.0F;
constexpr float kLinkPickTolerance = 8.0F;
// World offset of a duplicated node from its original.
constexpr float kDuplicateOffset = 30.0F;

bool HitTestBezier(utils::WrappedVector2 point, utils::WrappedVector2 start,
                   utils::WrappedVector2 end, float thickness) {
    const float kOffset = std::max(std::abs(end.x_ - start.x_) / 2.0f, 40.0f);
    utils::WrappedVector2 p0 = start;
    utils::WrappedVector2 p1 = {start.x_ + kOffset, start.y_};
    utils::WrappedVector2 p2 = {end.x_ - kOffset, end.y_};
    utils::WrappedVector2 p3 = end;

    utils::WrappedVector2 last_p = p0;
    const int kSegments = 24;
    for (int i = 1; i <= kSegments; ++i) {
        float t = static_cast<float>(i) / kSegments;
        float u = 1.0f - t;
        float tt = t * t;
        float uu = u * u;
        float uuu = uu * u;
        float ttt = tt * t;

        utils::WrappedVector2 p;
        p.x_ =
            uuu * p0.x_ + 3 * uu * t * p1.x_ + 3 * u * tt * p2.x_ + ttt * p3.x_;
        p.y_ =
            uuu * p0.y_ + 3 * uu * t * p1.y_ + 3 * u * tt * p2.y_ + ttt * p3.y_;

        if (utils::CheckCollisionPointLineWrapped(
                point, last_p, p, static_cast<int>(thickness))) {
            return true;
        }
        last_p = p;
    }
    return false;
}

}  // namespace

Application::Application(std::filesystem::path module_path)
    : module_folder_(std::move(module_path)),
      renderer_(kDefaultWidth, kDefaultHeight, "Nebula") {}

int Application::Run() {
    i18n::Translator::GetInstance().LoadDirectory("locales");
    i18n::Translator::GetInstance().SetLanguage("en");

    DrawInitialFrame();

    LoadModules();
    RegisterActions();
    BuildTopBar();
    saved_snapshot_ = Snapshot();

    while (!renderer_.ShouldClose() && !should_quit_) {
        ProcessInput();
        DrawFrame();
    }

    return 0;
}

void Application::DrawInitialFrame() {
    const utils::WrappedVector2 kScreenSize = renderer_.ScreenSize();
    camera_.SetViewport(kScreenSize.x_, kScreenSize.y_);

    renderer_.RenderFrame(
        camera_, render::FrameCallbacks{
                     .draw_links_ = {},
                     .draw_ui_ =
                         []() {
                             utils::DrawTextExWrapped(
                                 i18n::Tr("loading.module").c_str(),
                                 kLoadingTextPosition,
                                 kLoadingTextPosition, kLoadingTextSize,
                                 kSpacing,
                                 palette::Get().canvas_.loading_text_);
                         },
                     .draw_node_content_ = {},
                 });
}

void Application::LoadModules() {
    std::error_code error;
    if (!std::filesystem::is_directory(module_folder_, error) || error) {
        throw std::runtime_error("Module folder is missing or invalid: " +
                                 module_folder_.string());
    }

    std::vector<std::filesystem::path> module_paths;
    for (const auto &entry :
         std::filesystem::directory_iterator(module_folder_, error)) {
        if (error) {
            throw std::runtime_error("Unable to read module folder '" +
                                     module_folder_.string() +
                                     "': " + error.message());
        }
        if (!entry.is_regular_file(error) || error) {
            continue;
        }
        const std::string kExtension = entry.path().extension().string();
#if defined(_WIN32)
        if (kExtension == ".dll") {
#else
        if (kExtension == ".so") {
#endif
            module_paths.push_back(entry.path());
        }
    }
    if (error) {
        throw std::runtime_error("Unable to read module folder '" +
                                 module_folder_.string() +
                                 "': " + error.message());
    }
    std::sort(module_paths.begin(), module_paths.end());
    if (module_paths.empty()) {
        throw std::runtime_error("No module library was found in folder: " +
                                 module_folder_.string());
    }

    for (const auto &module_path : module_paths) {
        try {
            const core::ModuleId kId = loader_.Load(module_path);
            if (module_ == nullptr) {
                module_id_ = kId;
                module_ = loader_.Module(kId);
            }
        } catch (const std::exception &error) {
            throw std::runtime_error("Failed to load module '" +
                                     module_path.string() +
                                     "': " + error.what());
        }
    }

    if (module_ == nullptr) {
        throw std::runtime_error("No module could be resolved from folder: " +
                                 module_folder_.string());
    }

    utils::Logger::GetInstance().Log(
        utils::LogLevel::kInfo, std::source_location::current(),
        "Loaded {} module(s) from {}", loader_.Size(), module_folder_.string());

    core::DataType type_id = 1;
    while (module_->Types()->RegisterType(type_id) != nullptr) {
        ++type_id;
    }

    // The fields of the nodes report their changes here; they are applied to
    // the graph once the fields are done with the frame's input.
    node_renderer_ = module_->Capability<core::capa::IRendererCapability>();
    if (node_renderer_ != nullptr) {
        node_renderer_->SetPropertyChangeHandler(
            [this](core::NodeId node_id, const core::PropertyMap &changes) {
                pending_property_changes_.emplace_back(node_id, changes);
            });
    }

    // The catalog hands out the node type ids. The project starts empty: the
    // user adds nodes from the "Add Node" menu or with its shortcut.
    node_catalog_.Update(loader_);
    node_picker_.SetEntries(ui::EntriesFromCatalog(
        node_catalog_, [this](core::ModuleId id) { return ModuleName(id); }));

    auto *validator = module_->Capability<core::capa::IValidationCapability>();
    if (validator != nullptr) {
        std::unordered_map<core::DataType, std::string> registered_types;
        for (const auto &type_def : module_->Types()->Types()) {
            registered_types[type_def.id_] = std::string(type_def.name_);
        }
        std::unordered_map<core::NodeType, std::string> registered_node_types;
        for (const auto &node_meta : module_->Nodes()->GetAvailableNodes()) {
            registered_node_types[node_meta.type_] = node_meta.name_;
        }
        validator->InitializeTypes(registered_types);
        validator->InitializeNodeTypes(registered_node_types);
    }

    // The nodes take their colors from the palette: pins by type and by
    // whether they are linked, the line at the top by node and category.
    std::unordered_map<core::NodeType, utils::WrappedColor> accents;
    for (const core::NodeDescriptor &descriptor : node_catalog_.GetNodes()) {
        accents[descriptor.id_] =
            palette::NodeAccent(descriptor.name_, descriptor.category_);
    }
    renderer_.node_canvas_.SetPaint(ui::NodePaint{
        .type_name_ = [this](core::DataType type) { return TypeName(type); },
        .accent_ =
            [accents = std::move(accents)](core::NodeType type) {
                const auto kAccent = accents.find(type);
                return kAccent != accents.end() ? kAccent->second
                                                : palette::Get().accent_.none_;
            },
        .pin_linked_ =
            [this](core::NodeId node, core::PinId pin, bool is_input) {
                return !graph_.PinConnections(node, pin, is_input).empty();
            },
    });
}

//void Application::BuildMenus() {
//    // Register actions
//    actions::ActionManager &am = action_manager_;
//
//    am.RegisterAction({"view.recenter",
//                       "Recenter",
//                       {utils::WrappedKey::kNone, false, false, false},
//                       [this] { RecenterView(); }});
//
//    am.RegisterAction({"view.reset_zoom",
//                       "Zoom 100 %",
//                       {utils::WrappedKey::kNone, false, false, false},
//                       [this] { ResetZoom(); }});
//
//    am.RegisterAction({"node.add_menu",
//                       "Add Node",
//                       {utils::WrappedKey::kA, false, true, false},  // Shift+A
//                       [this] {
//                           // Nodes appear where the menu was opened, not
//                           // where the entry is clicked.
//                           OpenNodePicker(
//                               cursor_position_,
//                               camera_.ScreenToWorld(cursor_position_));
//                       }});
//
//    am.RegisterAction({"graph.validate",
//                       "Check Graph",
//                       {utils::WrappedKey::kNone, false, false, false},
//                       [this] { (void)ValidateGraph(); }});
//
//    am.RegisterAction({"file.new",
//                       "New",
//                       {utils::WrappedKey::kN, true, false, false},
//                       [this] { NewProject(); }});
//    am.RegisterAction({"file.open",
//                       "Open...",
//                       {utils::WrappedKey::kO, true, false, false},
//                       [this] { OpenProject(); }});
//    am.RegisterAction({"file.save",
//                       "Save",
//                       {utils::WrappedKey::kS, true, false, false},
//                       [this] { SaveProject(false); }});
//    am.RegisterAction({"file.save_as",
//                       "Save as...",
//                       {utils::WrappedKey::kS, true, true, false},
//                       [this] { SaveProject(true); }});
//    // Quit also asks about unsaved changes.
//    am.RegisterAction({"app.quit",
//                       "Quit",
//                       {utils::WrappedKey::kNone, false, false, false},
//                       [this] {
//                           if (ConfirmDiscardChanges()) {
//                               should_quit_ = true;
//                           }
//                       }});
//
//    // Build top bar
//    top_bar_.AddMenu("File")
//        .AddAction(am.GetAction("file.new")->display_name_,
//                   am.GetAction("file.new")->callback_,
//                   am.GetAction("file.new")->shortcut_.ToString())
//        .AddAction(am.GetAction("file.open")->display_name_,
//                   am.GetAction("file.open")->callback_,
//                   am.GetAction("file.open")->shortcut_.ToString())
//        .AddAction(am.GetAction("file.save")->display_name_,
//                   am.GetAction("file.save")->callback_,
//                   am.GetAction("file.save")->shortcut_.ToString())
//        .AddAction(am.GetAction("file.save_as")->display_name_,
//                   am.GetAction("file.save_as")->callback_,
//                   am.GetAction("file.save_as")->shortcut_.ToString())
//        .AddSeparator()
//        .AddAction(am.GetAction("app.quit")->display_name_,
//                   am.GetAction("app.quit")->callback_,
//                   am.GetAction("app.quit")->shortcut_.ToString());
//
//    top_bar_.AddMenu("Édition")
//        .AddAction("Couper (Ctrl+X)", [this] { CutSelection(); })
//        .AddAction("Copier (Ctrl+C)", [this] { CopySelection(); })
//        .AddAction("Coller (Ctrl+V)",
//                   [this] {
//                       // From the menu the cursor is on the menu: paste in
//                       // the middle of the view instead.
//                       PasteClipboard(camera_.ScreenToWorld(CanvasCenter()));
//                   })
//        .AddSeparator()
//        .AddAction("Dupliquer (Ctrl+D)", [this] { DuplicateSelection(); })
//        .AddAction("Supprimer (Suppr)", [this] { DeleteSelection(); });
//
//    top_bar_.AddMenu("Affichage")
//        .AddAction(am.GetAction("view.recenter")->display_name_,
//                   am.GetAction("view.recenter")->callback_,
//                   am.GetAction("view.recenter")->shortcut_.ToString())
//        .AddAction(am.GetAction("view.reset_zoom")->display_name_,
//                   am.GetAction("view.reset_zoom")->callback_,
//                   am.GetAction("view.reset_zoom")->shortcut_.ToString());
//
//    // Opened from the bar, the picker hangs under the menu title and the
//    // nodes appear in the middle of the view: the cursor is on the bar.
//    const std::size_t kNodeMenu = top_bar_.Menus().size();
//    top_bar_.AddMenu("Node")
//        .AddAction(
//            am.GetAction("node.add_menu")->display_name_,
//            [this, kNodeMenu] {
//                const utils::WrappedRectangle kTitle =
//                    top_bar_.TitleRect(kNodeMenu);
//                const utils::WrappedVector2 kCenter =
//                    camera_.ScreenToWorld(CanvasCenter());
//                OpenNodePicker(
//                    {kTitle.x_, top_bar_.Height()},
//                    FreeSpawnPosition({kCenter.x_ - kNodeHalfWidth,
//                                       kCenter.y_ - kNodeHalfHeight}));
//            },
//            am.GetAction("node.add_menu")->shortcut_.ToString())
//        .AddSeparator()
//        .AddAction(am.GetAction("graph.validate")->display_name_,
//                   am.GetAction("graph.validate")->callback_,
//                   am.GetAction("graph.validate")->shortcut_.ToString());
//}

void Application::RecenterView() {
    utils::WrappedVector2 center{0.0F, 0.0F};

    const auto &views = renderer_.node_canvas_.Views();
    if (!views.empty()) {
        utils::WrappedVector2 min{std::numeric_limits<float>::max(),
                                  std::numeric_limits<float>::max()};
        utils::WrappedVector2 max{std::numeric_limits<float>::lowest(),
                                  std::numeric_limits<float>::lowest()};
        for (const auto &[id, view] : views) {
            (void)id;
            const utils::WrappedRectangle &bounds = view->Bounds();
            min.x_ = std::min(min.x_, bounds.x_);
            min.y_ = std::min(min.y_, bounds.y_);
            max.x_ = std::max(max.x_, bounds.x_ + bounds.width_);
            max.y_ = std::max(max.y_, bounds.y_ + bounds.height_);
        }
        center = {(min.x_ + max.x_) / 2.0F, (min.y_ + max.y_) / 2.0F};
    }
    camera_.CenterOn(center, CanvasCenter());
}

void Application::ResetZoom() { camera_.SetZoom(1.0F, CanvasCenter()); }

utils::WrappedVector2 Application::CanvasCenter() const {
    const utils::WrappedVector2 kScreen = renderer_.ScreenSize();
    const float kTop = top_bar_.Height();
    return {kScreen.x_ / 2.0F, kTop + (kScreen.y_ - kTop) / 2.0F};
}

void Application::OpenNodePicker(utils::WrappedVector2 screen_position,
                                 utils::WrappedVector2 world_spawn) {
    top_bar_.Close();
    node_picker_.Open(screen_position, renderer_.ScreenSize().x_,
                      renderer_.ScreenSize().y_,
                      [this, world_spawn](core::NodeType type) {
                          CreateNode(type, world_spawn);
                      });
}

std::optional<core::NodeId> Application::CreateNode(
    core::NodeType type, utils::WrappedVector2 position) {
    const std::optional<core::NodeDescriptor> kDescriptor =
        node_catalog_.GetNode(type);
    core::IModule *module =
        kDescriptor ? loader_.Module(kDescriptor->module_id_) : nullptr;
    if (!kDescriptor || module == nullptr || module->Nodes() == nullptr) {
        ShowError(i18n::Tr("error.node_unavailable"));
        return std::nullopt;
    }

    core::capa::NodeConfiguration config;
    try {
        // A fresh configuration per node: each node gets its own copy of
        // the module's default values.
        config = module->Nodes()->GetNodeConfiguration(type);
    } catch (const std::exception &error) {
        ShowError(i18n::Tr("error.create_node", kDescriptor->name_, error.what()));
        return std::nullopt;
    }

    const core::NodeId kId =
        CreateNodeFromConfiguration(type, config, kDescriptor->name_, position);
    selected_connection_.reset();
    return kId;
}

core::NodeId Application::CreateNodeFromConfiguration(
    core::NodeType type, const core::capa::NodeConfiguration &config,
    std::string title, utils::WrappedVector2 position) {
    core::Node &node = graph_.CreateNode(type);

    for (const auto &pin : config.input_pins_) {
        graph_.AddInputPin(node.Id(), pin.name_, pin.type_);
    }

    for (const auto &pin : config.output_pins_) {
        graph_.AddOutputPin(node.Id(), pin.name_, pin.type_);
    }

    // Keep the ids chosen by the module: its fields read them back by id.
    for (const auto &[property_id, property] : config.default_properties_) {
        node.SetProperty(property_id, property);
    }
    renderer_.node_canvas_.AddNode(node, std::move(title), position);
    // The new node becomes the selection, so it can be moved right away.
    renderer_.node_canvas_.SetSelection({node.Id()});
    return node.Id();
}

utils::WrappedVector2 Application::FreeSpawnPosition(
    utils::WrappedVector2 position) const {
    // Several nodes created at the same place would hide each other: move
    // down-right until the spot is free.
    const auto &views = renderer_.node_canvas_.Views();
    bool taken = true;
    while (taken) {
        taken = false;
        for (const auto &[id, view] : views) {
            (void)id;
            const utils::WrappedRectangle &bounds = view->Bounds();
            if (std::abs(bounds.x_ - position.x_) < 1.0F &&
                std::abs(bounds.y_ - position.y_) < 1.0F) {
                position.x_ += kDuplicateOffset;
                position.y_ += kDuplicateOffset;
                taken = true;
                break;
            }
        }
    }
    return position;
}

utils::WrappedVector2 Application::SpawnPosition() const {
    return utils::WrappedVector2{cursor_position_.x_ - kNodeHalfWidth,
                                 cursor_position_.y_ - kNodeHalfHeight};
}

void Application::ProcessInput() {
    if (!pending_language_.empty()){
        if (i18n::Translator::GetInstance().SetLanguage(pending_language_)) {
            BuildTopBar();
            // Node picker entries / node titles use names too: refresh them here
            // if you want them translated (see below).
        }
        pending_language_.clear();
    }
    cursor_position_ = utils::GetCursorPositionWrapped();

    // The node picker goes first: while open it owns the mouse and the
    // keyboard. Its input is only read while open, because reading consumes
    // the typed characters.
    const bool kPickerWasOpen = node_picker_.IsOpen();
    bool picker_captured = false;
    if (kPickerWasOpen) {
        ui::NodePickerInput picker_input = ui::NodePicker::ReadInput();
        picker_input.screen_width_ = renderer_.ScreenSize().x_;
        picker_input.screen_height_ = renderer_.ScreenSize().y_;
        picker_input.opening_key_down_ =
            action_manager_.IsShortcutKeyDown("node.add_menu");
        picker_captured = node_picker_.Update(picker_input);
    }
    // Escape or a click outside closed the connection picker: the dropped
    // link is cancelled. A pick has already used it.
    if (link_drop_ && !node_picker_.IsOpen()) {
        link_drop_.reset();
    }

    // The top bar goes second.
    const bool kTopBarCaptured = top_bar_.Update(ui::TopBar::ReadInput());
    const bool kPointerCaptured =
        picker_captured || kTopBarCaptured || node_picker_.IsOpen();

    // The fields of the selected node go third: a click on a field (or an
    // open list hanging below the node) must not reach the canvas.
    RefreshNodeFields();
    ui::ComponentInput field_input =
        ui::ComponentInput::Read(camera_.ScreenToWorld(cursor_position_));
    if (kPointerCaptured) {
        field_input.left_pressed_ = false;
    }
    const std::optional<core::NodeId> kEditedBefore = EditedNode();
    // Keys used by a field this frame (even the Enter or Escape that ends
    // the edit) must not reach the editor shortcuts.
    const bool kWasTyping = node_fields_.IsEditingText();
    const bool kFieldsCaptured = UpdateNodeFields(field_input);

    // Typing a search must not trigger shortcuts.
    const bool kKeyboardCaptured = kPickerWasOpen || node_picker_.IsOpen();
    renderer_.ProcessInput(camera_, kPointerCaptured || kFieldsCaptured);

    // A click that selects a node can also reach its fields right away.
    const std::optional<core::NodeId> kEditedAfter = EditedNode();
    if (!kFieldsCaptured && field_input.left_pressed_ && kEditedAfter &&
        kEditedAfter != kEditedBefore) {
        ui::ComponentInput click_only;
        click_only.cursor_ = field_input.cursor_;
        click_only.left_pressed_ = true;
        click_only.left_down_ = field_input.left_down_;
        click_only.double_click_ = field_input.double_click_;
        click_only.shift_ = field_input.shift_;
        click_only.time_ = field_input.time_;
        UpdateNodeFields(click_only);
    }

    // While typing in a field, keys (Ctrl+C/V/A, Suppr...) belong to the
    // field.
    const bool kTyping = kWasTyping || node_fields_.IsEditingText();
    if (!kKeyboardCaptured && !kTyping) {
        action_manager_.ProcessShortcuts();
    }

    const bool kCanvasClicked =
        !kPointerCaptured && !kFieldsCaptured && utils::IsLeftClicked();

    if (kCanvasClicked) {
        for (const auto &[id, view] : renderer_.node_canvas_.Views()) {
            (void)id;
            view->ClearErrorPin();
        }
        SelectConnectionAt(camera_.ScreenToWorld(cursor_position_));
    }

    HandleConnectionRequest();
    HandleLinkDrop();
    notifications_.Prune(utils::GetTimeWrapped());

    if (kKeyboardCaptured || kTyping) {
        return;
    }

    const bool kControlDown =
        utils::IsKeyDownWrapped(utils::WrappedKey::kLeftControl) ||
        utils::IsKeyDownWrapped(utils::WrappedKey::kRightControl);
    if (utils::IsKeyPressedWrapped(utils::WrappedKey::kDelete)) {
        DeleteSelection();
    }
    if (kControlDown && utils::IsKeyPressedWrapped(utils::WrappedKey::kD)) {
        DuplicateSelection();
    }
    if (kControlDown && utils::IsKeyPressedWrapped(utils::WrappedKey::kC)) {
        CopySelection();
    }
    if (kControlDown && utils::IsKeyPressedWrapped(utils::WrappedKey::kX)) {
        CutSelection();
    }
    if (kControlDown && utils::IsKeyPressedWrapped(utils::WrappedKey::kV)) {
        PasteClipboard(camera_.ScreenToWorld(cursor_position_));
    }

    if (utils::IsKeyPressedWrapped(utils::WrappedKey::kH)) {
        if (utils::IsCursorHiddenWrapped()) {
            utils::ShowCursorWrapped();
        } else {
            utils::HideCursorWrapped();
        }
    }
}

std::optional<core::NodeId> Application::EditedNode() const {
    const std::vector<core::NodeId> kSelected =
        renderer_.node_canvas_.SelectedNodes();
    if (kSelected.size() != 1) {
        return std::nullopt;
    }
    return kSelected.front();
}

void Application::RefreshNodeFields() {
    // Fields of removed nodes are forgotten.
    std::erase_if(node_components_, [this](const auto &entry) {
        return !renderer_.node_canvas_.Views().contains(entry.first);
    });
    if (const auto kFocused = node_fields_.FocusedNode();
        kFocused && !renderer_.node_canvas_.Views().contains(*kFocused)) {
        node_fields_.ClearNode(*kFocused);
    }

    for (const auto &[id, view] : renderer_.node_canvas_.Views()) {
        core::capa::ComponentList components;
        const core::Node *node = graph_.GetNode(id);
        if (node != nullptr && node_renderer_ != nullptr &&
            node_renderer_->SupportsNodeType(node->Type())) {
            try {
                components = node_renderer_->GetNodeComponents(
                    id, node->Type(), node->Properties());
            } catch (const std::exception &error) {
                utils::Logger::GetInstance().Log(
                    utils::LogLevel::kError, std::source_location::current(),
                    "Fields of node {} unavailable: {}", id, error.what());
            }
        }
        view->SetContentSize(ui::ComponentAdapter::PreferredSize(components));
        node_components_[id] = std::move(components);
    }
}

bool Application::UpdateNodeFields(const ui::ComponentInput &input) {
    const std::optional<core::NodeId> kEdited = EditedNode();
    if (!kEdited) {
        // Nothing is edited any more (selection cleared or several nodes).
        node_fields_.CancelEdit();
        return false;
    }
    const auto &views = renderer_.node_canvas_.Views();
    const auto kView = views.find(*kEdited);
    if (kView == views.end()) {
        return false;
    }
    const bool kCaptured =
        node_fields_.Update(*kEdited, node_components_[*kEdited],
                            kView->second->ContentBounds(), input);
    for (std::string &message : node_fields_.TakeMessages()) {
        ShowError(std::move(message));
    }
    ApplyPropertyChanges();
    return kCaptured;
}

void Application::ApplyPropertyChanges() {
    if (pending_property_changes_.empty()) {
        return;
    }
    // Take them: applying may not add new ones, but be safe.
    auto changes = std::move(pending_property_changes_);
    pending_property_changes_.clear();

    const auto kTitle = [this](core::NodeId node_id) {
        const auto &views = renderer_.node_canvas_.Views();
        const auto kView = views.find(node_id);
        return kView == views.end() ? std::string{"?"} : kView->second->Title();
    };
    for (const auto &[node_id, properties] : changes) {
        const ui::PropertyChangeOutcome kOutcome = ui::ApplyPropertyChange(
            graph_, module_ != nullptr ? module_->Nodes() : nullptr, node_id,
            properties, [this](core::DataType type) { return TypeName(type); },
            kTitle);

        const auto &views = renderer_.node_canvas_.Views();
        const auto kView = views.find(node_id);
        if (kOutcome.applied_) {
            const core::Node *node = graph_.GetNode(node_id);
            if (!kOutcome.pin_changes_.empty() && node != nullptr &&
                kView != views.end()) {
                kView->second->Refresh(*node);
            }
            continue;
        }

        std::string message = kOutcome.error_;
        if (kOutcome.blocked_pin_ && kView != views.end()) {
            kView->second->SetErrorPin(kOutcome.blocked_pin_->pin_id_,
                                       kOutcome.blocked_pin_->is_input_);
        }
        if (!kOutcome.blocking_connections_.empty()) {
            // Select only the link, so Suppr removes it and nothing else.
            renderer_.node_canvas_.SetSelection({});
            node_fields_.CancelEdit();
            selected_connection_ = kOutcome.blocking_connections_.front();
            message += kOutcome.blocking_connections_.size() == 1
                           ? i18n::Tr("error.link_selected")
                           : i18n::Tr("error.first_link_selected");
        }
        ShowError(std::move(message));
    }
    // Show the new values this frame already.
    RefreshNodeFields();
}

void Application::HandleConnectionRequest() {
    const auto kPending = renderer_.node_canvas_.PopPendingConnectionRequest();
    if (!kPending) {
        return;
    }

    ReportConnectionOutcome(ui::RequestConnection(
        graph_, kPending->first, kPending->second,
        [this](core::DataType type) { return TypeName(type); }));
}

void Application::ReportConnectionOutcome(
    const ui::ConnectionOutcome &outcome) {
    // A replaced link no longer exists: it cannot stay selected.
    if (selected_connection_ &&
        std::find(outcome.replaced_.begin(), outcome.replaced_.end(),
                  *selected_connection_) != outcome.replaced_.end()) {
        selected_connection_.reset();
    }
    if (outcome.Succeeded() || outcome.error_.empty()) {
        return;
    }

    if (outcome.faulty_pin_) {
        const auto &views = renderer_.node_canvas_.Views();
        if (const auto kView = views.find(outcome.faulty_pin_->node_id_);
            kView != views.end()) {
            kView->second->SetErrorPin(
                outcome.faulty_pin_->pin_id_,
                outcome.faulty_pin_->part_ == ui::HitPart::kInputPin);
        }
    }
    ShowError(outcome.error_);
}

void Application::HandleLinkDrop() {
    const std::optional<ui::LinkDrop> kDrop =
        renderer_.node_canvas_.PopPendingLinkDrop();
    if (!kDrop) {
        return;
    }

    std::vector<ui::NodePickerEntry> entries;
    if (const auto kDragged =
            ui::FindDraggedPin(graph_, node_catalog_, kDrop->pin_)) {
        const core::ModuleId kModule = kDragged->module_id_;
        entries = ui::LinkDropEntries(
            node_catalog_, *kDragged,
            [this](core::ModuleId id) { return ModuleName(id); },
            [this, kModule](core::DataType type) {
                return TypeName(kModule, type);
            });
    }

    top_bar_.Close();
    link_drop_ = kDrop;
    // The picker opens where the link was released (the cursor, this frame).
    node_picker_.OpenForConnection(
        std::move(entries), camera_.WorldToScreen(kDrop->world_),
        renderer_.ScreenSize().x_, renderer_.ScreenSize().y_,
        [this, kDrop](const ui::NodePickerEntry &entry) {
            link_drop_.reset();
            CreateLinkedNode(entry, *kDrop);
        });
}

void Application::CreateLinkedNode(const ui::NodePickerEntry &entry,
                                   const ui::LinkDrop &drop) {
    if (!entry.pin_ || !graph_.HasNode(drop.pin_.node_id_)) {
        return;
    }
    const std::vector<core::NodeId> kPreviousSelection =
        renderer_.node_canvas_.SelectedNodes();
    const std::optional<core::NodeId> kNode =
        CreateNode(entry.type_, drop.world_);
    if (!kNode) {
        return;
    }

    // Moved so that the linked pin sits on the drop point.
    const auto &views = renderer_.node_canvas_.Views();
    const core::Node *node = graph_.GetNode(*kNode);
    const auto kView = views.find(*kNode);
    if (node != nullptr && kView != views.end()) {
        if (const auto kPin = ui::ResolvePickerPin(*node, *entry.pin_)) {
            if (const auto kPinPosition = kView->second->GetPinPosition(
                    kPin->pin_id_, entry.pin_->is_input_)) {
                kView->second->MoveBy({drop.world_.x_ - kPinPosition->x_,
                                       drop.world_.y_ - kPinPosition->y_});
            }
        }
    }

    const ui::ConnectionOutcome kOutcome =
        ui::LinkNewNode(graph_, drop.pin_, *kNode, *entry.pin_,
                        [this](core::DataType type) { return TypeName(type); });
    if (!kOutcome.Succeeded()) {
        // LinkNewNode removed the node: its view goes too.
        renderer_.node_canvas_.RemoveMissingNodes(graph_);
        renderer_.node_canvas_.SetSelection(kPreviousSelection);
    }
    ReportConnectionOutcome(kOutcome);
}

void Application::SelectConnectionAt(utils::WrappedVector2 world) {
    selected_connection_.reset();

    // A node (or one of its pins) above a link takes the click.
    if (renderer_.node_canvas_.HitTest(world)) {
        return;
    }

    const float kTolerance = kLinkPickTolerance / camera_.Zoom();
    const auto &views = renderer_.node_canvas_.Views();
    for (const auto &[id, connection] : graph_.GetAllConnections()) {
        if (!views.contains(connection.from_node_) ||
            !views.contains(connection.to_node_)) {
            continue;
        }
        const auto kStartPos = views.at(connection.from_node_)
                                   ->GetPinPosition(connection.out_pin_, false);
        const auto kEndPos = views.at(connection.to_node_)
                                 ->GetPinPosition(connection.in_pin_, true);
        if (kStartPos && kEndPos &&
            HitTestBezier(world, *kStartPos, *kEndPos, kTolerance)) {
            selected_connection_ = id;
            return;
        }
    }
}

void Application::DeleteSelection() {
    if (selected_connection_) {
        graph_.Disconnect(*selected_connection_);
        selected_connection_.reset();
    }

    const std::vector<core::NodeId> kSelected =
        renderer_.node_canvas_.SelectedNodes();
    if (kSelected.empty()) {
        return;
    }
    // Graph::RemoveNode also removes every connection of the node.
    for (const core::NodeId kId : kSelected) {
        graph_.RemoveNode(kId);
    }
    renderer_.node_canvas_.RemoveMissingNodes(graph_);
}

void Application::DuplicateSelection() {
    const std::vector<core::NodeId> kSelected =
        renderer_.node_canvas_.SelectedNodes();
    if (kSelected.empty()) {
        return;
    }

    std::vector<core::NodeId> copies;
    copies.reserve(kSelected.size());
    for (const core::NodeId kId : kSelected) {
        const auto &views = renderer_.node_canvas_.Views();
        const auto kView = views.find(kId);
        if (kView == views.end()) {
            continue;
        }
        std::string title = kView->second->Title();
        const utils::WrappedRectangle kBounds = kView->second->Bounds();

        // Same type, pins and properties; no connection.
        const core::Node &copy = graph_.DuplicateNode(kId);
        renderer_.node_canvas_.AddNode(
            copy, std::move(title),
            {kBounds.x_ + kDuplicateOffset, kBounds.y_ + kDuplicateOffset});
        copies.push_back(copy.Id());
    }

    // The copies replace the originals in the selection, so they can be
    // moved right away.
    renderer_.node_canvas_.SetSelection(copies);
    selected_connection_.reset();
}

void Application::CopySelection() {
    std::vector<ui::PlacedNode> nodes;
    const auto &views = renderer_.node_canvas_.Views();
    for (const core::NodeId kId : renderer_.node_canvas_.SelectedNodes()) {
        const auto kView = views.find(kId);
        if (kView == views.end()) {
            continue;
        }
        nodes.push_back(ui::PlacedNode{
            .id_ = kId,
            .title_ = kView->second->Title(),
            .position_ = {kView->second->Bounds().x_,
                          kView->second->Bounds().y_},
        });
    }
    clipboard_.Copy(graph_, nodes);
}

void Application::CutSelection() {
    // Without a selected node there is nothing to cut: keep the clipboard.
    if (renderer_.node_canvas_.SelectedNodes().empty()) {
        return;
    }
    CopySelection();
    DeleteSelection();
}

void Application::PasteClipboard(utils::WrappedVector2 world_anchor) {
    if (clipboard_.Empty()) {
        return;
    }

    std::vector<core::NodeId> pasted_ids;
    for (ui::PlacedNode &pasted : clipboard_.Paste(graph_, world_anchor)) {
        const core::Node *node = graph_.GetNode(pasted.id_);
        if (node == nullptr) {
            continue;
        }
        renderer_.node_canvas_.AddNode(*node, std::move(pasted.title_),
                                       pasted.position_);
        pasted_ids.push_back(pasted.id_);
    }

    // The pasted nodes become the selection, so they can be moved right away.
    renderer_.node_canvas_.SetSelection(pasted_ids);
    selected_connection_.reset();
}

std::string Application::TypeName(core::DataType type) const {
    if (module_ == nullptr || module_->Types() == nullptr) {
        return {};
    }
    return std::string(module_->Types()->TypeName(type));
}

std::string Application::TypeName(core::ModuleId module_id,
                                  core::DataType type) {
    core::IModule *module = loader_.Module(module_id);
    if (module == nullptr || module->Types() == nullptr) {
        return {};
    }
    return std::string(module->Types()->TypeName(type));
}

std::string Application::ModuleName(core::ModuleId module_id) const {
    const core::IModule *module = loader_.Module(module_id);
    return module != nullptr ? std::string(module->Name())
                             : i18n::Tr("module.fallback", module_id);
}

void Application::ShowError(std::string message) {
    notifications_.Push(std::move(message), utils::GetTimeWrapped());
}

bool Application::ValidateGraph() {
    const auto *k_validator =
        module_ != nullptr
            ? module_->Capability<core::capa::IValidationCapability>()
            : nullptr;
    if (k_validator == nullptr) {
        ShowError(i18n::Tr("error.no_validation"));
        return false;
    }

    const auto kResult = ui::ValidateGraphForCodegen(
        graph_, renderer_.node_canvas_, *k_validator);
    if (!kResult.is_valid_) {
        for (const auto &error : kResult.errors_) {
            ShowError(error.message_);
        }
        return false;
    }

    notifications_.Push(i18n::Tr("info.graph_valid"),
                        utils::GetTimeWrapped());
    return true;
}

void Application::DrawLinks(const render::Camera &camera) {
    (void)camera;  // Unused but passed by callback
    const auto &views = renderer_.node_canvas_.Views();
    for (const auto &[id, connection] : graph_.GetAllConnections()) {
        if (!views.contains(connection.from_node_) ||
            !views.contains(connection.to_node_)) {
            continue;
        }
        const auto kStartPos = views.at(connection.from_node_)
                                   ->GetPinPosition(connection.out_pin_, false);
        const auto kEndPos = views.at(connection.to_node_)
                                 ->GetPinPosition(connection.in_pin_, true);

        if (kStartPos && kEndPos) {
            // A link has the color of its type, white while selected.
            const bool kIsSelected =
                selected_connection_ && *selected_connection_ == id;
            const auto kColor =
                kIsSelected
                    ? palette::Get().link_.selected_
                    : palette::TypeColor(TypeName(connection.data_type_));
            utils::DrawLineBezierWrapped(*kStartPos, *kEndPos,
                                         kIsSelected
                                             ? kSelectedConnectionThickness
                                             : kConnectionThickness,
                                         kColor);
        }
    }

    if (auto ghost_link = renderer_.node_canvas_.GetConnectionDragLine()) {
        utils::DrawLineBezierWrapped(ghost_link->first, ghost_link->second,
                                     kConnectionThickness,
                                     palette::Get().link_.ghost_);
    }
    // The dropped link stays drawn while the picker offers the nodes.
    if (link_drop_) {
        if (const auto kView = views.find(link_drop_->pin_.node_id_);
            kView != views.end()) {
            if (const auto kStart = kView->second->GetPinPosition(
                    link_drop_->pin_.pin_id_,
                    link_drop_->pin_.part_ == ui::HitPart::kInputPin)) {
                utils::DrawLineBezierWrapped(*kStart, link_drop_->world_,
                                             kConnectionThickness,
                                             palette::Get().link_.ghost_);
            }
        }
    }
}

void Application::DrawFrame() {
    renderer_.RenderFrame(
        camera_, render::FrameCallbacks{
                     .draw_links_ =
                         [this](const render::Camera &cam) { DrawLinks(cam); },
                     // Screen space, after the canvas: pan and zoom never
                     // move the bar.
                     .draw_ui_ =
                         [this]() {
                             notifications_.Draw(renderer_.ScreenSize(),
                                                 utils::GetTimeWrapped());
                             top_bar_.Draw();
                             node_picker_.Draw();
                         },
                     // World space, right after each node.
                     .draw_node_content_ =
                         [this](const ui::NodeView &view) {
                             const auto kComponents =
                                 node_components_.find(view.NodeId());
                             if (kComponents == node_components_.end()) {
                                 return;
                             }
                             node_fields_.Draw(view.NodeId(),
                                               kComponents->second,
                                               view.ContentBounds(),
                                               EditedNode() == view.NodeId(),
                                               1.0F / camera_.Zoom());
                         }});
}

project::NebulaDocument Application::BuildDocument() const {
    project::NebulaDocument document;
    document.metadata_ = project_metadata_;

    const auto &views = renderer_.node_canvas_.Views();
    for (const auto &[id, node] : graph_.GetAllNodes()) {
        project::NebulaNode saved;
        saved.id_ = id;
        saved.type_ = node.Type();
        if (const auto kDescriptor = node_catalog_.GetNode(node.Type())) {
            saved.type_name_ = kDescriptor->name_;
        }
        for (const core::Pin &pin : node.InputPins()) {
            saved.inputs_.push_back({pin.id_, pin.name_, pin.type_});
        }
        for (const core::Pin &pin : node.OutputPins()) {
            saved.outputs_.push_back({pin.id_, pin.name_, pin.type_});
        }
        saved.properties_ = node.Properties();
        if (const auto kView = views.find(id); kView != views.end()) {
            saved.title_ = kView->second->Title();
            saved.x_ = kView->second->Bounds().x_;
            saved.y_ = kView->second->Bounds().y_;
        }
        document.nodes_.push_back(std::move(saved));
    }
    for (const auto &[id, connection] : graph_.GetAllConnections()) {
        (void)id;
        document.connections_.push_back(
            {connection.from_node_, connection.out_pin_, connection.to_node_,
             connection.in_pin_});
    }
    return document;
}

std::string Application::Snapshot() const {
    project::NebulaDocument document = BuildDocument();
    document.metadata_ = {};  // Timestamps must not make a project "dirty".
    return project::ToJsonString(document);
}

bool Application::HasUnsavedChanges() const {
    try {
        return Snapshot() != saved_snapshot_;
    } catch (const project::NebulaFileError &) {
        return true;  // Unserializable content: treat as modified.
    }
}

bool Application::ConfirmDiscardChanges() {
    if (!HasUnsavedChanges()) {
        return true;
    }
    top_bar_.Close();
    switch (project::AskSaveChanges([this] { DrawFrame(); })) {
        case project::SaveChoice::kYes:
            return SaveProject(false);
        case project::SaveChoice::kNo:
            return true;
        default:
            return false;
    }
}

bool Application::SaveProject(bool save_as) {
    std::filesystem::path path = project_path_;
    if (save_as || path.empty()) {
        const std::filesystem::path kStart =
            project_path_.empty() ? std::filesystem::current_path()
                                  : project_path_.parent_path();
        top_bar_.Close();
        const auto kChosen =
            project::PickSaveFile(kStart, [this] { DrawFrame(); });
        if (!kChosen) {
            return false;
        }
        path = *kChosen;
        if (path.extension() != ".nebula") {
            path += ".nebula";
        }
        project_metadata_.project_name_ = path.stem().string();
    }

    const std::string kNow = project::NowIso8601();
    if (project_metadata_.created_at_.empty()) {
        project_metadata_.created_at_ = kNow;
    }
    project_metadata_.modified_at_ = kNow;

    try {
        project::WriteNebulaFile(path, BuildDocument());
    } catch (const std::exception &error) {
        ShowError(i18n::Tr("error.save_failed", error.what()));
        return false;
    }
    project_path_ = path;
    saved_snapshot_ = Snapshot();
    return true;
}

void Application::ClearGraph() {
    std::vector<core::NodeId> ids;
    for (const auto &[id, node] : graph_.GetAllNodes()) {
        (void)node;
        ids.push_back(id);
    }
    for (const core::NodeId kId : ids) {
        graph_.RemoveNode(kId);
    }
    renderer_.node_canvas_.RemoveMissingNodes(graph_);
    renderer_.node_canvas_.SetSelection({});
    selected_connection_.reset();
    link_drop_.reset();
    node_fields_.CancelEdit();
    pending_property_changes_.clear();
    node_components_.clear();
}

void Application::NewProject() {
    if (!ConfirmDiscardChanges()) {
        return;
    }
    ClearGraph();
    project_path_.clear();
    project_metadata_ = {};
    saved_snapshot_ = Snapshot();
}

void Application::OpenProject() {
    if (!ConfirmDiscardChanges()) {
        return;
    }
    const std::filesystem::path kStart = project_path_.empty()
                                             ? std::filesystem::current_path()
                                             : project_path_.parent_path();
    top_bar_.Close();
    const auto kSelected =
        project::PickOpenFile(kStart, [this] { DrawFrame(); });
    if (!kSelected) {
        return;
    }
    const std::filesystem::path kPath = *kSelected;

    // 1. Read and validate everything BEFORE touching the current project.
    project::NebulaDocument document;
    try {
        document = project::ReadNebulaFile(kPath);
    } catch (const std::exception &error) {
        ShowError(i18n::Tr("error.open_failed", error.what()));
        return;
    }
    for (const project::NebulaNode &node : document.nodes_) {
        const auto kDescriptor = node_catalog_.GetNode(node.type_);
        if (!kDescriptor || (!node.type_name_.empty() &&
                             kDescriptor->name_ != node.type_name_)) {
            ShowError(i18n::Tr("error.open_unknown_node", node.id_, node.type_name_));
            return;
        }
    }

    // 2. Replace the current project.
    ClearGraph();
    std::unordered_map<core::NodeId, core::NodeId> node_map;
    std::unordered_map<core::NodeId,
                       std::unordered_map<core::PinId, core::PinId>>
        input_map;
    std::unordered_map<core::NodeId,
                       std::unordered_map<core::PinId, core::PinId>>
        output_map;

    for (const project::NebulaNode &saved : document.nodes_) {
        core::Node &node = graph_.CreateNode(saved.type_);
        node_map[saved.id_] = node.Id();
        for (const project::NebulaPin &pin : saved.inputs_) {
            input_map[saved.id_][pin.id_] =
                graph_.AddInputPin(node.Id(), pin.name_, pin.type_);
        }
        for (const project::NebulaPin &pin : saved.outputs_) {
            output_map[saved.id_][pin.id_] =
                graph_.AddOutputPin(node.Id(), pin.name_, pin.type_);
        }
        for (const auto &[property_id, property] : saved.properties_) {
            node.SetProperty(property_id, property);
        }
        std::string title = saved.title_;
        if (title.empty()) {
            title = node_catalog_.GetNode(saved.type_)->name_;
        }
        renderer_.node_canvas_.AddNode(node, std::move(title),
                                       {saved.x_, saved.y_});
    }

    std::size_t skipped = 0;
    for (const project::NebulaConnection &c : document.connections_) {
        try {
            graph_.Connect(node_map.at(c.source_node_id_),
                           output_map.at(c.source_node_id_).at(c.source_pin_),
                           node_map.at(c.target_node_id_),
                           input_map.at(c.target_node_id_).at(c.target_pin_));
        } catch (const std::exception &) {
            ++skipped;  // e.g. pin types no longer compatible.
        }
    }
    if (skipped > 0) {
        ShowError(std::to_string(skipped) +
                  i18n::Tr("error.connections_skipped", skipped));
    }

    renderer_.node_canvas_.SetSelection({});
    RecenterView();
    project_path_ = kPath;
    project_metadata_ = document.metadata_;
    saved_snapshot_ = Snapshot();
}

void Application::BuildTopBar() {
    using i18n::Tr;
    actions::ActionManager &am = action_manager_;
    top_bar_.Clear();

    const auto kAdd = [&am](ui::Menu &menu, const char *id) {
        const auto *action = am.GetAction(id);
        menu.AddAction(Tr(action->display_name_), action->callback_,
                       action->shortcut_.ToString());
    };

    // File
    ui::Menu &file = top_bar_.AddMenu(Tr("menu.file"));
    kAdd(file, "file.new");
    kAdd(file, "file.open");
    kAdd(file, "file.save");
    kAdd(file, "file.save_as");
    file.AddSeparator();
    kAdd(file, "app.quit");

    // Edit
    top_bar_.AddMenu(Tr("menu.edit"))
        .AddAction(Tr("action.edit_cut"), [this] { CutSelection(); })
        .AddAction(Tr("action.edit_copy"), [this] { CopySelection(); })
        .AddAction(Tr("action.edit_paste"),
                   [this] {
                       PasteClipboard(camera_.ScreenToWorld(CanvasCenter()));
                   })
        .AddSeparator()
        .AddAction(Tr("action.edit_duplicate"),
                   [this] { DuplicateSelection(); })
        .AddAction(Tr("action.edit_delete"), [this] { DeleteSelection(); });

    // View
    ui::Menu &view = top_bar_.AddMenu(Tr("menu.view"));
    kAdd(view, "view.recenter");
    kAdd(view, "view.reset_zoom");

    // Node (the index must be read right before AddMenu)
    const std::size_t kNodeMenu = top_bar_.Menus().size();
    top_bar_.AddMenu(Tr("menu.node"))
        .AddAction(
            Tr(am.GetAction("node.add_menu")->display_name_),
            [this, kNodeMenu] {
                const utils::WrappedRectangle kTitle =
                    top_bar_.TitleRect(kNodeMenu);
                const utils::WrappedVector2 kCenter =
                    camera_.ScreenToWorld(CanvasCenter());
                OpenNodePicker(
                    {kTitle.x_, top_bar_.Height()},
                    FreeSpawnPosition({kCenter.x_ - kNodeHalfWidth,
                                       kCenter.y_ - kNodeHalfHeight}));
            },
            am.GetAction("node.add_menu")->shortcut_.ToString())
        .AddSeparator()
        .AddAction(Tr(am.GetAction("graph.validate")->display_name_),
                   am.GetAction("graph.validate")->callback_,
                   am.GetAction("graph.validate")->shortcut_.ToString());

    // Language: one entry per file of locales/
    ui::Menu &language = top_bar_.AddMenu(Tr("menu.language"));
    const auto &translator = i18n::Translator::GetInstance();
    for (const i18n::LanguageInfo &lang : translator.Languages()) {
        const bool kActive = lang.code_ == translator.CurrentLanguage();
        language.AddAction((kActive ? "> " : "  ") + lang.name_,
                           [this, code = lang.code_] {
                               pending_language_ = code;
                           });
    }
}

void Application::RegisterActions() {
    actions::ActionManager &am = action_manager_;

    am.RegisterAction({"view.recenter", "action.view_recenter",
                       {utils::WrappedKey::kNone, false, false, false},
                       [this] { RecenterView(); }});
    am.RegisterAction({"view.reset_zoom", "action.view_reset_zoom",
                       {utils::WrappedKey::kNone, false, false, false},
                       [this] { ResetZoom(); }});
    am.RegisterAction({"node.add_menu", "action.node_add",
                       {utils::WrappedKey::kA, false, true, false},
                       [this] {
                           OpenNodePicker(
                               cursor_position_,
                               camera_.ScreenToWorld(cursor_position_));
                       }});
    am.RegisterAction({"graph.validate", "action.graph_validate",
                       {utils::WrappedKey::kNone, false, false, false},
                       [this] { (void)ValidateGraph(); }});
    am.RegisterAction({"file.new", "action.file_new",
                       {utils::WrappedKey::kN, true, false, false},
                       [this] { NewProject(); }});
    am.RegisterAction({"file.open", "action.file_open",
                       {utils::WrappedKey::kO, true, false, false},
                       [this] { OpenProject(); }});
    am.RegisterAction({"file.save", "action.file_save",
                       {utils::WrappedKey::kS, true, false, false},
                       [this] { SaveProject(false); }});
    am.RegisterAction({"file.save_as", "action.file_save_as",
                       {utils::WrappedKey::kS, true, true, false},
                       [this] { SaveProject(true); }});
    am.RegisterAction({"app.quit", "action.app_quit",
                       {utils::WrappedKey::kNone, false, false, false},
                       [this] {
                           if (ConfirmDiscardChanges()) {
                               should_quit_ = true;
                           }
                       }});
}

}  // namespace editor