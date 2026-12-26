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
#include "authentication_agent.h"
#include <set>

namespace JappeStudios::JappeOS::AuthenticationAgent
{
    class LoginMonitor
    {
    public:
        virtual ~LoginMonitor() = default;
        virtual std::set<std::string> GetLogins() const = 0;
        DaemonCore::Utils::Event<> OnChanged;
    };

    std::unique_ptr<AuthenticationListener> CreatePolkitListener(std::unique_ptr<LoginMonitor> monitor);
    std::unique_ptr<AuthenticationListener> CreatePolkitListener();
}
