/*
 * jappeos_authentication_agent, Authentication agent service for JappeOS.
 * Copyright (C) 2026  The JappeOS team.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as
 * published by the Free Software Foundation, either version 3 of the
 * License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "authentication_agent_service.h"
#include "polkit_agent_listener.h"

#include <limits.h>
#include <ranges>
#include <string_view>

namespace JappeStudios::JappeOS::AuthenticationAgent
{
    namespace
    {
        void RequireSignature(const Message& message, const char* signature)
        {
            if (!dbus_message_has_signature(message.GetRawMessage(), signature))
                throw DBusException(DBUS_ERROR_INVALID_ARGS, "Invalid method arguments");
        }
    }

    // AuthenticationAgentService

    const ObjectPath AuthenticationAgentService::BASE_OBJECT("/org/jappeos/Authentication1");
    const InterfaceName AuthenticationAgentService::BASE_INTERFACE("org.jappeos.Authentication1");

    AuthenticationAgentService::AuthenticationAgentService() :
        AuthenticationAgentService(CreatePolkitListener())
    {
    }

    AuthenticationAgentService::AuthenticationAgentService(std::unique_ptr<AuthenticationListener> listener) :
        _conn(DaemonCore::Daemon::GetConnection()),
        _object(_conn, BASE_OBJECT),
        _iface(_object.CreateInterface(BASE_INTERFACE)),
        _authenticationAgent(std::move(listener))
    {
        _iface.RegisterMethod("GetSessions", [&](const Message& m) { OnGetSessions(m); });

        _authenticationAgent.OnSessionAdded.Subscribe([this](uint64_t id, const auto& session)
        {
            auto object = std::make_unique<SessionObject>(id, session);
            const auto path = object->GetObjectPath();
            _sessions.emplace(id, std::move(object));
            EmitSessionAdded(path);
        });
        _authenticationAgent.OnSessionRemoved.Subscribe([this](const uint64_t id)
        {
            if (const auto node = _sessions.extract(id); !node.empty())
                EmitSessionRemoved(node.mapped()->GetObjectPath());
        });

        _authenticationAgent.Start();
    }

    void AuthenticationAgentService::EmitSessionAdded(const ObjectPath& path) const
    {
        auto sig = Message::CreateSignal(_object.GetPath(), _iface.GetName(), "SessionAdded");
        sig.SetArgs(path);
        sig.Send(_conn);
    }

    void AuthenticationAgentService::EmitSessionRemoved(const ObjectPath& path) const
    {
        auto sig = Message::CreateSignal(_object.GetPath(), _iface.GetName(), "SessionRemoved");
        sig.SetArgs(path);
        sig.Send(_conn);
    }

    void AuthenticationAgentService::OnGetSessions(const Message& message) const
    {
        RequireSignature(message, "");
        std::vector<ObjectPath> paths;
        for (const auto &object: _sessions | std::views::values)
            paths.push_back(object->GetObjectPath());

        auto ret = Message::CreateMethodReturn(message);
        ret.SetArgs(paths);
        ret.Send(_conn);
    }

    // SessionObject

    SessionObject::SessionObject(const uint64_t id, std::shared_ptr<AuthenticationSession> session) :
        _conn(DaemonCore::Daemon::GetConnection()),
        _object(_conn, AuthenticationAgentService::BASE_OBJECT.Child("Session").Child(std::to_string(id))),
        _iface(_object.CreateInterface(AuthenticationAgentService::BASE_INTERFACE.Child("Session"))),
        _session(std::move(session)),
        _lastStatus(_session->GetStatus())
    {
        _iface.RegisterProperty<std::string>("ActionId",       [this] { return _session->GetRequest().actionId; });
        _iface.RegisterProperty<std::string>("Message",        [this] { return _session->GetRequest().message; });
        _iface.RegisterProperty<std::string>("IconName",       [this] { return _session->GetRequest().iconName; });
        _iface.RegisterProperty<std::string>("LoginSessionId", [this] { return _session->GetRequest().loginSessionId; });
        _iface.RegisterProperty<std::map<std::string, std::string>>("Details", [this] { return _session->GetRequest().details; });
        _iface.RegisterProperty<std::vector<std::tuple<std::string, std::string>>>("Identities", [this] { return _session->GetRequest().identities; });
        _iface.RegisterProperty<std::string>("State",          [this] { return _session->GetStatus().state; });
        _iface.RegisterProperty<std::string>("SelectedIdentity", [this] { return _session->GetStatus().selectedIdentity; });
        _iface.RegisterProperty<std::string>("Prompt",         [this] { return _session->GetStatus().prompt; });
        _iface.RegisterProperty<bool>("EchoOn",                [this] { return _session->GetStatus().echoOn; });
        _iface.RegisterProperty<uint64_t>("PromptId",          [this] { return _session->GetStatus().promptId; });
        _iface.RegisterProperty<std::string>("InfoMessage",    [this] { return _session->GetStatus().infoMessage; });
        _iface.RegisterProperty<std::string>("ErrorMessage",   [this] { return _session->GetStatus().errorMessage; });
        _iface.RegisterProperty<uint32_t>("AttemptsRemaining", [this] { return _session->GetStatus().attemptsRemaining; });

        _iface.RegisterMethod("SelectIdentity", [&](const Message& m) { OnSelectIdentity(m); });
        _iface.RegisterMethod("Respond",        [&](const Message& m) { OnRespond(m); });
        _iface.RegisterMethod("Cancel",         [&](const Message& m) { OnCancel(m); });

        _changed =   _session->OnChanged  .Subscribe([this] { EmitPropertiesChanged(); });
        _completed = _session->OnCompleted.Subscribe([this] { EmitCompleted(); });
    }

    SessionObject::~SessionObject()
    {
        _session->OnChanged.Unsubscribe(_changed);
        _session->OnCompleted.Unsubscribe(_completed);
    }

    void SessionObject::EmitPropertiesChanged()
    {
        const auto& status = _session->GetStatus();
        std::map<std::string, DBusVariant> changes;
        auto add = [&](const char* name, auto member)
        {
            if (_lastStatus.*member != status.*member)
                changes.emplace(name, DBusVariant::make(status.*member));
        };

        add("State", &SessionStatus::state);
        add("SelectedIdentity", &SessionStatus::selectedIdentity);
        add("Prompt", &SessionStatus::prompt);
        add("EchoOn", &SessionStatus::echoOn);
        add("PromptId", &SessionStatus::promptId);
        add("InfoMessage", &SessionStatus::infoMessage);
        add("ErrorMessage", &SessionStatus::errorMessage);
        add("AttemptsRemaining", &SessionStatus::attemptsRemaining);

        if (changes.empty())
            return;

        auto sig = Message::CreateSignal(
            _object.GetPath(),
            InterfaceName("org.freedesktop.DBus.Properties"),
            "PropertiesChanged"
        );

        sig.SetArgs(_iface.GetName().ToString(), changes, std::vector<std::string>{});
        sig.Send(_conn);

        _lastStatus = status;
    }

    void SessionObject::EmitCompleted() const
    {
        auto sig = Message::CreateSignal(_object.GetPath(), _iface.GetName(), "Completed");
        sig.SetArgs(_session->GetStatus().state);
        sig.Send(_conn);
    }

    void SessionObject::OnSelectIdentity(const Message& message) const
    {
        RequireSignature(message, "s");
        const auto [identity] = message.GetArgs<std::string>();
        Reply(message, _session->SelectIdentity(identity));
    }

    void SessionObject::OnRespond(const Message& message) const
    {
        RequireSignature(message, "ts");

        // Borrow the response directly from the message for this synchronous call.
        dbus_uint64_t promptId;
        const char* response;
        if (!dbus_message_get_args(
            message.GetRawMessage(),
            nullptr,
            DBUS_TYPE_UINT64,
            &promptId,
            DBUS_TYPE_STRING,
            &response,
            DBUS_TYPE_INVALID))
            throw DBusException(DBUS_ERROR_INVALID_ARGS, "Invalid response arguments");

        // Polkit writes one line per prompt to a blocking helper pipe.
        const std::string_view answer(response);
        if (answer.size() >= PIPE_BUF || answer.find('\n') != std::string_view::npos)
            throw DBusException(DBUS_ERROR_INVALID_ARGS, "Expected one response line shorter than PIPE_BUF");

        Reply(message, _session->Respond(promptId, response));
    }

    void SessionObject::OnCancel(const Message& message) const
    {
        RequireSignature(message, "");
        Reply(message, _session->Cancel());
    }

    void SessionObject::Reply(const Message& message, const SessionError error) const
    {
        switch (error)
        {
            case SessionError::InvalidState:
                throw DBusException("org.jappeos.Authentication1.Error.InvalidState", "Unexpected operation");
            case SessionError::InvalidIdentity:
                throw DBusException("org.jappeos.Authentication1.Error.InvalidIdentity", "Unknown identity");
            case SessionError::InvalidPrompt:
                throw DBusException("org.jappeos.Authentication1.Error.InvalidPrompt", "Prompt is no longer current");
            case SessionError::AuthenticationFailed:
                throw DBusException("org.jappeos.Authentication1.Error.AuthenticationFailed", "Cannot start authentication");
            case SessionError::None:
                Message::CreateMethodReturn(message).Send(_conn);
        }
    }
}
