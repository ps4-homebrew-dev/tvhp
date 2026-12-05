// The connect view: the saved servers, the add/edit dialog and its focus
// handling, and connecting.
#include <algorithm>
#include <string>

#include <RmlUi/Core/Elements/ElementFormControlInput.h>

#include "app.h"
#include "RmlUi/RmlUi_Backend.h"
#include "app_internal.h"
#include "icons.h"
#include "keymap.h"

using namespace appdetail;

namespace {
  // The dialog's rows: the text fields, then Save and Cancel. Up/down go from
  // row to row, left/right between the buttons. With an on-screen keyboard
  // (a console), OK on a field brings it up: it covers the screen, so not
  // on every field passed on the way. With a real keyboard, the field with
  // the focus takes what is typed, and Enter goes on to the next.
  struct FormField { const char* input; const char* var; }; // var: data-value
  constexpr FormField kFormFields[] = {
    {"in-name", "name"},
    {"in-host", "host"},
    {"in-port", "port"},
    {"in-user", "user"},
    {"in-pass", "pass"},
  };
  constexpr int kButtonRow = (int)(sizeof(kFormFields) / sizeof(kFormFields[0]));
  constexpr int kFormRowCount = kButtonRow + 1;
  constexpr const char* kButtons[] = {"btn-save", "btn-cancel"};

  // The on-screen keyboard closed without text: how long the Return it sends
  // when confirmed (an emptied field) may take to come, held back until its
  // release (gamepad::HoldOk), a frame or two. Later, it was cancelled, and
  // the next OK is someone's. And after typing, how long OK is ignored, so
  // that the press that closed the keyboard, should it come through too,
  // does not open it again.
  constexpr double kKeyboardReturnSec = 0.2;
  constexpr double kKeyboardOkQuietSec = 0.5;
}

void App::RebuildServerRows() {
  server_rows_.clear();
  server_rows_.reserve(config_.Count());
  for (const ServerProfile& p : config_.Servers()) {
    ServerRow row;
    row.name = p.Label();
    row.detail = p.Detail();
    server_rows_.push_back(std::move(row));
  }

  server_count_ = (int)server_rows_.size();
  // sel_server_ == server_count_ is "Add a server".
  sel_server_ = std::clamp(sel_server_, 0, server_count_);
  model_.DirtyVariable("servers");
  model_.DirtyVariable("server_count");
  model_.DirtyVariable("sel_server");
}

void App::LoadFormFromSelection() {
  const ServerProfile* p = config_.At(sel_server_);
  if (p) {
    cfg_name_ = p->name;
    cfg_host_ = p->host;
    cfg_port_ = p->port;
    cfg_user_ = p->user;
    cfg_pass_ = p->pass;
  } else {
    cfg_name_.clear();
    cfg_host_.clear();
    cfg_port_ = "9982";
    cfg_user_.clear();
    cfg_pass_.clear();
  }
  model_.DirtyVariable("name");
  model_.DirtyVariable("host");
  model_.DirtyVariable("port");
  model_.DirtyVariable("user");
  model_.DirtyVariable("pass");
}

ServerProfile App::FormToProfile() const {
  ServerProfile p;
  p.name = cfg_name_;
  p.host = cfg_host_;
  p.port = cfg_port_.empty() ? std::string("9982") : std::string(cfg_port_);
  p.user = cfg_user_;
  p.pass = cfg_pass_;
  return p;
}

// Adding leaves sel_server_ past the end of the list, which is how
// SaveServer() knows to append.
void App::OpenServerDialog(bool add_new) {
  if (add_new)
    sel_server_ = (int)config_.Count();
  else if (!config_.At(sel_server_))
    return; // nothing to edit

  LoadFormFromSelection();
  bind_dialog_ = add_new ? "add" : "edit";
  bind_dialog_title_ = add_new ? "Add server" : "Edit server";
  bind_status_.clear(); // not a connection error in the dialog
  SetZone(Zone::ServerForm);
  model_.DirtyVariable("sel_server");
  model_.DirtyVariable("dialog");
  model_.DirtyVariable("dialog_title");
  model_.DirtyVariable("status");

  FocusFormRow(0, 0);
  if (!Backend::HasScreenKeyboard())
    Backend::StartTextInput(); // until the dialog closes
}

void App::CloseServerDialog() {
  if (bind_dialog_.empty())
    return;
  EndFormEdit(true);
  Backend::StopTextInput();

  bind_dialog_.clear();
  bind_dialog_title_.clear();
  model_.DirtyVariable("dialog");
  model_.DirtyVariable("dialog_title");

  // Adding abandoned: back on a row of the list.
  sel_server_ = std::clamp(sel_server_, 0, server_count_);
  model_.DirtyVariable("sel_server");

  SetZone(Zone::ServerList);
  // Off the text fields, so the keyboard closes.
  if (document_)
    document_->Focus();
}

void App::SaveServer() {
  const ServerProfile p = FormToProfile();
  if (!p.Valid()) {
    bind_status_ = "Enter a hostname first";
    model_.DirtyVariable("status");
    return;
  }

  if (sel_server_ >= (int)config_.Count())
    sel_server_ = config_.Add(p);
  else
    config_.Update(sel_server_, p);

  // The last used server is the last one that connected, not this one.
  config_.Save(config_path_);
  RebuildServerRows();
  LoadFormFromSelection();
  CloseServerDialog();
}

void App::DeleteSelectedServer() {
  const ServerProfile* p = config_.At(sel_server_);
  if (!p)
    return;
  const int index = sel_server_;
  OpenConfirm("Delete " + p->Label() + "?", "Its address and login are forgotten.", "Delete",
    [this, index] {
      config_.Remove(index);
      config_.Save(config_path_);
      sel_server_ = std::min(index, (int)config_.Count());
      RebuildServerRows();
      LoadFormFromSelection();
      ShowToast("Server deleted", icon::kDelete);
    });
}

// Options on a server: what can be done with it; on "Add a server", adding.
void App::OpenServerMenu() {
  const ServerProfile* p = config_.At(sel_server_);
  if (!p) {
    OpenServerDialog(true);
    return;
  }
  OpenContextMenu(p->Label(), {
    {"Connect", nullptr, [this](int) { StartConnect(); }},
    {"Edit server", nullptr, [this](int) { OpenServerDialog(false); }},
    {"Delete server", nullptr, [this](int) { DeleteSelectedServer(); }},
    {"Add a server", nullptr, [this](int) { OpenServerDialog(true); }},
    InputTraceItem(),
  });
}

void App::ScheduleReconnect(int index, double delay) {
  if (!config_.At(index))
    return;
  auto_index_ = index;
  auto_at_ = Now() + delay;
}

void App::CancelReconnect() {
  if (auto_index_ < 0)
    return;
  auto_index_ = -1;
  auto_tries_ = 0;
  // Without "trying again".
  if (connect_state_ != ConnectState::Busy && !connect_error_.empty())
    Set(bind_status_, Rml::String(connect_error_), "status");
}

void App::StartConnect() {
  if (connect_state_ == ConnectState::Busy)
    return;

  const ServerProfile* p = config_.At(sel_server_);
  if (!p) {
    OpenServerDialog(true); // the "Add a server" row
    return;
  }

  if (connect_thread_.joinable())
    connect_thread_.join();

  bind_status_ = "Connecting to " + p->Label() + "...";
  connecting_index_ = sel_server_;
  model_.DirtyVariable("status");

  const std::string host = p->host;
  const std::string user = p->user;
  const std::string pass = p->pass;
  const int port = p->PortNumber();

  connect_error_.clear();
  connect_state_ = ConnectState::Busy;
  connect_thread_ = std::thread([this, host, port, user, pass]() {
    std::string error;
    if (!client_.Connect(host, port, user, pass, error))
      {
	connect_error_ = error;
	connect_state_ = ConnectState::Failed;
	return;
      }
    client_.StartAsync();
    connect_state_ = ConnectState::Success;
  });
}

void App::PollConnectState() {
  const ConnectState state = connect_state_.load();
  if (state != ConnectState::Success && state != ConnectState::Failed)
    return;

  if (connect_thread_.joinable())
    connect_thread_.join();

  connect_state_ = ConnectState::Idle;

  if (state == ConnectState::Failed) {
    bind_status_ = connect_error_;
    if (auto_index_ >= 0) {
      constexpr int n = sizeof(kReconnectDelaysSec) / sizeof(kReconnectDelaysSec[0]);
      const double delay = kReconnectDelaysSec[std::min(++auto_tries_, n - 1)];
      ScheduleReconnect(auto_index_, delay);
      bind_status_ += ". Trying again in " + std::to_string((int)delay) + " s";
    }
    model_.DirtyVariable("status");
    return;
  }
  auto_index_ = -1;
  auto_tries_ = 0;

  // The next launch starts with it.
  if (connecting_index_ >= 0) {
    config_.SetLastUsed(connecting_index_);
    config_.Save(config_path_);
  }
  if (const ServerProfile* p = config_.At(connecting_index_))
    icons_.Start(&client_, p->host + "_" + std::to_string(p->PortNumber()), p->host, p->user,
                 p->pass);
  SwitchToMain();
}

// The dialog row with the focus (kButtonRow for Save and Cancel); -1 for
// none. 'button': which of the two.
int App::CurrentFormRow(int* button) const
{
  Rml::Element* focused = document_->GetFocusLeafNode();
  auto is = [focused](Rml::Element* el) {
    return el && focused && (el == focused || focused->GetParentNode() == el);
  };
  for (int i = 0; i < kButtonRow; ++i)
    if (is(document_->GetElementById(kFormFields[i].input)))
      return i;
  for (int b = 0; b < 2; ++b)
    if (is(document_->GetElementById(kButtons[b])))
      {
	if (button)
	  *button = b;
	return kButtonRow;
      }
  return -1;
}

// A row's field, or (the last row) one of the buttons.
void App::FocusFormRow(int row, int button)
{
  row = std::clamp(row, 0, kFormRowCount - 1);
  const char* id = row == kButtonRow ? kButtons[std::clamp(button, 0, 1)] : kFormFields[row].input;
  Rml::Element* el = document_->GetElementById(id);
  if (!el)
    return;
  el->Focus();
  // A real keyboard types straight in: the text selected, so it is
  // replaced, as when tabbing into a field.
  if (row != kButtonRow && !Backend::HasScreenKeyboard())
    if (auto* input = dynamic_cast<Rml::ElementFormControlInput*>(el))
      input->Select();
}

// A row's field's text in the data model.
Rml::String* App::FormValue(int row)
{
  Rml::String* const values[] = {&cfg_name_, &cfg_host_, &cfg_port_, &cfg_user_, &cfg_pass_};
  return row >= 0 && row < kButtonRow ? values[row] : nullptr;
}

void App::SetFormValue(int row, const Rml::String& text)
{
  if (Rml::String* value = FormValue(row))
    {
      *value = text;
      model_.DirtyVariable(kFormFields[row].var);
    }
}

// The on-screen keyboard for a field. The field is cleared first: the
// keyboard starts empty, and its text goes in the field's place.
void App::EditFormField(int row)
{
  EndFormEdit(true);
  Rml::String* value = FormValue(row);
  if (!value)
    return;
  FocusFormRow(row, 0);

  edit_row_ = row;
  edit_old_ = *value;
  edit_closed_at_ = 0.0;
  edit_text_count_ = Backend::TextInputCount();
  SetFormValue(row, "");
  Backend::StartTextInput();
}

// 'keep': what was typed; else the text from before.
void App::EndFormEdit(bool keep)
{
  if (edit_row_ < 0)
    return;
  const int row = edit_row_;
  edit_row_ = -1;
  edit_ended_at_ = Now();
  Backend::StopTextInput(); // the on-screen keyboard's
  if (!keep)
    SetFormValue(row, edit_old_);
}

// The on-screen keyboard gone: its text came (or its Return will), or it was
// cancelled.
void App::PollFormEdit()
{
  if (edit_row_ < 0 || Backend::ScreenKeyboardShown())
    return;
  if (Backend::TextInputCount() != edit_text_count_)
    {
      EndFormEdit(true);
      return;
    }
  if (edit_closed_at_ <= 0.0)
    edit_closed_at_ = Now();
  else if (Now() - edit_closed_at_ > kKeyboardReturnSec)
    EndFormEdit(false);
}

void App::HandleKeyConnect(Rml::Event& event, int key)
{
  CancelReconnect(); // someone is here to choose
  if (zone_ == Zone::ServerList)
    {
      switch (keymap::Command(key))
	{
	case keymap::Cmd::Up:
	  MoveSelection(-1);
	  break;
	case keymap::Cmd::Down:
	  MoveSelection(+1);
	  break;
	case keymap::Cmd::Options:
	  OpenServerMenu();
	  break;
	case keymap::Cmd::Secondary: // Options > Edit
	  OpenServerDialog(false);
	  break;
	case keymap::Cmd::Remove: // Options > Delete
	  DeleteSelectedServer();
	  break;
	case keymap::Cmd::Ok:
	case keymap::Cmd::PlayPause:
	  StartConnect();
	  break;
	default:
	  return;
	}
      event.StopPropagation();
      return;
    }

  const bool ok = key == Rml::Input::KI_RETURN || key == Rml::Input::KI_NUMPADENTER;

  // The on-screen keyboard is up: it has the controller, and nothing here
  // is ours. Closed, the Return after its text (none for an emptied field)
  // says it was confirmed; any other key, that it was cancelled, and goes
  // on as usual.
  if (edit_row_ >= 0)
    {
      if (Backend::ScreenKeyboardShown())
	{
	  event.StopPropagation();
	  return;
	}
      if (ok)
	{
	  EndFormEdit(true);
	  event.StopPropagation();
	  return;
	}
      EndFormEdit(false);
    }

  // The press that closed the on-screen keyboard, if it comes through.
  if (ok && Now() - edit_ended_at_ < kKeyboardOkQuietSec)
    {
      event.StopPropagation();
      return;
    }

  // The dialog has text fields, so Escape alone closes it: Cmd::Back is
  // Backspace too, which the fields need.
  if (key == Rml::Input::KI_ESCAPE)
    {
      CloseServerDialog();
      event.StopPropagation();
      return;
    }

  int button = 0;
  const int row = CurrentFormRow(&button);
  switch (key)
    {
    case Rml::Input::KI_UP:
      FocusFormRow(row < 0 ? 0 : row - 1, 0);
      break;
    case Rml::Input::KI_DOWN:
      FocusFormRow(row < 0 ? 0 : row + 1, 0);
      break;
    case Rml::Input::KI_LEFT:
    case Rml::Input::KI_RIGHT:
      if (row != kButtonRow)
	return; // the caret's, in a field
      FocusFormRow(row, key == Rml::Input::KI_LEFT ? 0 : 1);
      break;
    case Rml::Input::KI_RETURN:
    case Rml::Input::KI_NUMPADENTER:
      if (row < 0 || row == kButtonRow)
	return; // Enter clicks the button
      if (Backend::HasScreenKeyboard())
	EditFormField(row);
      else
	FocusFormRow(row + 1, 0); // on to the next field, then Save
      break;
    default:
      return;
    }
  event.StopPropagation();
}
