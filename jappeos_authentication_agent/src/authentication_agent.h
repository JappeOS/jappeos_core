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
#include "authentication_session.h"

namespace JappeStudios::JappeOS::AuthenticationAgent
{
    class AuthenticationAgent;

    class AuthenticationListener
    {
    public:
        virtual ~AuthenticationListener() = default;
        virtual void Start(AuthenticationAgent& agent) = 0;
    };

    /** Owns active sessions until all completion callbacks have returned. */
    class AuthenticationAgent
    {
    public:
        explicit AuthenticationAgent(std::unique_ptr<AuthenticationListener> listener);
        ~AuthenticationAgent();

        void Start();
        void AddSession(std::shared_ptr<AuthenticationSession> session);
        void CancelLogin(const std::string& loginSessionId);

        DaemonCore::Utils::Event<uint64_t, const std::shared_ptr<AuthenticationSession>&> OnSessionAdded;
        DaemonCore::Utils::Event<uint64_t> OnSessionRemoved;

    private:
        std::unique_ptr<AuthenticationListener> _listener;
        std::map<uint64_t, std::shared_ptr<AuthenticationSession>> _sessions;
        uint64_t _nextId = 1;
        guint _cleanup = 0;

        void ScheduleCleanup();
        void RemoveCompleted();
    };
}
