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

#include "authentication_agent.h"

namespace JappeStudios::JappeOS::AuthenticationAgent
{
    AuthenticationAgent::AuthenticationAgent(std::unique_ptr<AuthenticationListener> listener) :
        _listener(std::move(listener))
    {
    }

    AuthenticationAgent::~AuthenticationAgent()
    {
        for (auto& [id, session] : _sessions)
            session->Cancel();
        if (_cleanup)
            g_source_remove(_cleanup);
        RemoveCompleted();
        _listener.reset();
    }

    void AuthenticationAgent::Start()
    {
        _listener->Start(*this);
    }

    void AuthenticationAgent::AddSession(std::shared_ptr<AuthenticationSession> session)
    {
        const auto id = _nextId++;
        _sessions.emplace(id, session);
        session->OnFinished.Subscribe([this] { ScheduleCleanup(); });
        OnSessionAdded(id, session);
        session->Begin();
    }

    void AuthenticationAgent::CancelLogin(const std::string& loginSessionId)
    {
        for (auto& [id, session] : _sessions)
            if (session->GetRequest().loginSessionId == loginSessionId)
                session->Cancel();
    }

    void AuthenticationAgent::ScheduleCleanup()
    {
        if (_cleanup)
            return;

        _cleanup = g_idle_add([](gpointer data) -> gboolean
        {
            auto& agent = *static_cast<AuthenticationAgent*>(data);
            agent._cleanup = 0;
            agent.RemoveCompleted();
            return G_SOURCE_REMOVE;
        }, this);
    }

    void AuthenticationAgent::RemoveCompleted()
    {
        std::erase_if(_sessions, [this](const auto& entry)
        {
            if (!entry.second->IsCompleted())
                return false;
            OnSessionRemoved(entry.first);
            return true;
        });
    }
}
