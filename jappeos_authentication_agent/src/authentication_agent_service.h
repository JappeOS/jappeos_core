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
#include "daemon.h"
#include "authentication_agent.h"
#include "logging/logger.h"

using namespace JappeStudios::JappeOS::DaemonCore::DBus;

namespace JappeStudios::JappeOS::AuthenticationAgent
{
    class SessionObject;

    /** Exposes pending authentication requests via org.jappeos.Authentication1. */
    class AuthenticationAgentService : public DaemonCore::DaemonClass
    {
    public:
        explicit AuthenticationAgentService();
        explicit AuthenticationAgentService(std::unique_ptr<AuthenticationListener> listener);

        static const ObjectPath BASE_OBJECT;
        static const InterfaceName BASE_INTERFACE;

    private:
        Connection& _conn;
        Object      _object;
        Interface&  _iface;

        std::map<uint64_t, std::unique_ptr<SessionObject>> _sessions;
        // Destroy the agent while its event subscribers and D-Bus objects still exist.
        AuthenticationAgent _authenticationAgent;

        void EmitSessionAdded(const ObjectPath& path) const;
        void EmitSessionRemoved(const ObjectPath& path) const;
        void OnGetSessions(const Message& message) const;

    private:
        CREATE_LOGGER("AuthenticationAgentService")
    };

    /** D-Bus representation of a single authentication conversation. */
    class SessionObject
    {
    public:
        SessionObject(uint64_t id, std::shared_ptr<AuthenticationSession> session);
        ~SessionObject();
        ObjectPath GetObjectPath() const { return _object.GetPath(); }

    private:
        Connection& _conn;
        Object      _object;
        Interface&  _iface;

        std::shared_ptr<AuthenticationSession> _session;
        SessionStatus _lastStatus;
        size_t _changed;
        size_t _completed;

        void OnSelectIdentity(const Message& message) const;
        void OnRespond(const Message& message) const;
        void OnCancel(const Message& message) const;
        void Reply(const Message& message, SessionError error) const;
        void EmitPropertiesChanged();
        void EmitCompleted() const;

    private:
        CREATE_LOGGER("SessionObject")
    };
}
