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

#include "authentication_session.h"

#include <algorithm>
#include <utility>

namespace JappeStudios::JappeOS::AuthenticationAgent
{
    AuthenticationSession::AuthenticationSession(
        AuthenticationRequest request,
        std::unique_ptr<AuthenticationConversation> conversation,
        const unsigned int timeoutMs) :
        _request(std::move(request)),
        _conversation(std::move(conversation)),
        _timeoutMs(timeoutMs)
    {
        _conversation->OnRequest.Subscribe([this](const char* prompt, const bool echo)
        {
            if (_completed) return;
            _status.state = "waiting-for-response";
            _status.prompt = prompt;
            _status.echoOn = echo;
            ++_status.promptId;
            WaitForInput();
            OnChanged();
        });
        _conversation->OnInfo.Subscribe([this](const char* text)
        {
            if (_completed) return;
            _status.infoMessage = text;
            OnChanged();
        });
        _conversation->OnError.Subscribe([this](const char* text)
        {
            if (_completed) return;
            _status.errorMessage = text;
            OnChanged();
        });
        _conversation->OnAttemptCompleted.Subscribe([this](const bool success) { AttemptCompleted(success); });
        _conversation->OnCancelled.Subscribe([this] { Cancel(); });
    }

    AuthenticationSession::~AuthenticationSession()
    {
        StopWaiting();
        if (_retry)
            g_source_remove(_retry);
    }

    void AuthenticationSession::Begin()
    {
        if (_request.identities.empty())
            Complete(AuthenticationResult::BackendError);
        else if (_request.identities.size() == 1)
            SelectIdentity(std::get<0>(_request.identities.front()));
        else
            WaitForInput();
    }

    SessionError AuthenticationSession::SelectIdentity(const std::string& identity)
    {
        if (_status.state != "selecting-identity")
            return SessionError::InvalidState;
        if (std::ranges::none_of(_request.identities, [&](const auto& entry)
            { return std::get<0>(entry) == identity; }))
            return SessionError::InvalidIdentity;

        StopWaiting();
        _status.selectedIdentity = identity;
        return StartAttempt();
    }

    SessionError AuthenticationSession::StartAttempt()
    {
        _status.state = "authenticating";
        OnChanged();
        if (!_conversation->Start(_status.selectedIdentity))
        {
            Complete(AuthenticationResult::BackendError);
            return SessionError::AuthenticationFailed;
        }
        return SessionError::None;
    }

    SessionError AuthenticationSession::Respond(const uint64_t promptId, const char* response)
    {
        if (_status.state != "waiting-for-response")
            return SessionError::InvalidState;
        if (_status.promptId != promptId)
            return SessionError::InvalidPrompt;

        StopWaiting();
        _status.state = "authenticating";
        _status.infoMessage.clear();
        _status.errorMessage.clear();
        OnChanged();
        _conversation->Respond(response);
        return SessionError::None;
    }

    void AuthenticationSession::AttemptCompleted(const bool success)
    {
        if (_completed || _retry) return;
        if (success)
            return Complete(AuthenticationResult::Succeeded);
        if (--_status.attemptsRemaining == 0)
            return Complete(AuthenticationResult::Failed);

        StopWaiting();
        _status.state = "authenticating";
        OnChanged();

        // Leave the old helper's completed signal before replacing it.
        _retry = g_idle_add([](gpointer data) -> gboolean
        {
            auto& session = *static_cast<AuthenticationSession*>(data);
            session._retry = 0;
            session.StartAttempt();
            return G_SOURCE_REMOVE;
        }, this);
    }

    SessionError AuthenticationSession::Cancel()
    {
        if (_completed)
            return SessionError::InvalidState;
        Complete(AuthenticationResult::Cancelled);
        return SessionError::None;
    }

    void AuthenticationSession::Complete(const AuthenticationResult result)
    {
        if (_completed) return;
        _completed = true;

        StopWaiting();
        if (_retry)
            g_source_remove(std::exchange(_retry, 0));

        switch (result)
        {
            case AuthenticationResult::Succeeded: _status.state = "succeeded"; break;
            case AuthenticationResult::Cancelled: _status.state = "cancelled"; break;
            default: _status.state = "failed"; break;
        }

        OnChanged();
        OnCompleted();
        _conversation->Finish(result);
        OnFinished();
    }

    void AuthenticationSession::WaitForInput()
    {
        if (_timeout)
            g_source_remove(_timeout);
        _timeout = g_timeout_add(_timeoutMs, [](gpointer data) -> gboolean
        {
            auto& session = *static_cast<AuthenticationSession*>(data);
            session._timeout = 0;
            session.Cancel();
            return G_SOURCE_REMOVE;
        }, this);
    }

    void AuthenticationSession::StopWaiting()
    {
        if (_timeout)
            g_source_remove(std::exchange(_timeout, 0));
        _status.prompt.clear();
        _status.echoOn = false;
    }
}
