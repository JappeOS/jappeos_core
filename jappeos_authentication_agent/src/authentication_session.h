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

#pragma once
#include <glib.h>
#include <map>
#include <memory>
#include <tuple>
#include <vector>

#include "utils/event.h"

namespace JappeStudios::JappeOS::AuthenticationAgent
{
    struct AuthenticationRequest
    {
        std::string actionId;
        std::string message;
        std::string iconName;
        std::string loginSessionId;
        std::map<std::string, std::string> details;
        std::vector<std::tuple<std::string, std::string>> identities;
    };

    enum class AuthenticationResult { Succeeded, Failed, Cancelled, BackendError };
    enum class SessionError { None, InvalidState, InvalidIdentity, InvalidPrompt, AuthenticationFailed };

    /** One authority request, possibly spanning several helper conversations. */
    class AuthenticationConversation
    {
    public:
        virtual ~AuthenticationConversation() = default;
        virtual bool Start(const std::string& identity) = 0;
        virtual void Respond(const char* response) = 0;
        virtual void Finish(AuthenticationResult result) = 0;

        DaemonCore::Utils::Event<const char*, bool> OnRequest;
        DaemonCore::Utils::Event<const char*> OnInfo;
        DaemonCore::Utils::Event<const char*> OnError;
        DaemonCore::Utils::Event<bool> OnAttemptCompleted;
        DaemonCore::Utils::Event<> OnCancelled;
    };

    struct SessionStatus
    {
        std::string state = "selecting-identity";
        std::string selectedIdentity;
        std::string prompt;
        bool echoOn = false;
        uint64_t promptId = 0;
        std::string infoMessage;
        std::string errorMessage;
        uint32_t attemptsRemaining = 3;
    };

    class AuthenticationSession
    {
    public:
        AuthenticationSession(AuthenticationRequest request,
                              std::unique_ptr<AuthenticationConversation> conversation,
                              unsigned int timeoutMs = 120000);
        ~AuthenticationSession();

        const AuthenticationRequest& GetRequest() const { return _request; }
        const SessionStatus& GetStatus() const { return _status; }
        bool IsCompleted() const { return _completed; }

        void Begin();
        SessionError SelectIdentity(const std::string& identity);
        SessionError Respond(uint64_t promptId, const char* response);
        SessionError Cancel();

        DaemonCore::Utils::Event<> OnChanged;
        DaemonCore::Utils::Event<> OnCompleted;
        DaemonCore::Utils::Event<> OnFinished;

    private:
        const AuthenticationRequest _request;
        std::unique_ptr<AuthenticationConversation> _conversation;
        SessionStatus _status;
        const unsigned int _timeoutMs;
        guint _timeout = 0;
        guint _retry = 0;
        bool _completed = false;

        void WaitForInput();
        void StopWaiting();
        SessionError StartAttempt();
        void AttemptCompleted(bool success);
        void Complete(AuthenticationResult result);
    };
}
