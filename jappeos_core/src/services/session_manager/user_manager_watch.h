/*
 * jappeos_core, Core system management daemon for JappeOS.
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

#include <algorithm>
#include "../../utils/dbus_peer.h"

namespace JappeStudios::JappeOS::JappeOSCore::Services::SessionManager
{
    // A user manager can replace its private socket during daemon-reexec while
    // the units it supervises continue running. Keep the watch session-scoped.
    class UserManagerWatch : public std::enable_shared_from_this<UserManagerWatch>
    {
    public:
        UserManagerWatch(
            std::string address,
            std::function<void()> disconnected,
            std::function<void()> restored,
            std::function<void(const std::exception&)> failed
        ) : _address(std::move(address)),
            _disconnected(std::move(disconnected)),
            _restored(std::move(restored)),
            _failed(std::move(failed))
        {
            Connect();
        }

        ~UserManagerWatch()
        {
            if (_retry)
                g_source_remove(_retry);
        }

        bool IsReconnecting() const { return !_peer; }

        Connection& GetConnection() const
        {
            if (!_peer)
                throw DBusException(DBUS_ERROR_DISCONNECTED, "User manager is reconnecting");
            return _peer->GetConnection();
        }

        void Watch(SignalSubscription subscription)
        {
            _subscriptions.push_back(std::make_unique<SignalSubscription>(std::move(subscription)));
        }

    private:
        std::string _address;
        std::function<void()> _disconnected, _restored;
        std::function<void(const std::exception&)> _failed;
        std::unique_ptr<Utils::DBusPeer> _peer;
        std::vector<std::unique_ptr<SignalSubscription>> _subscriptions;
        guint _retry = 0;
        guint _delay = 250;

        void Connect()
        {
            _peer = std::make_unique<Utils::DBusPeer>(_address);
            Watch(GetConnection().SubscribeSignal(
                "org.freedesktop.DBus.Local",
                ObjectPath("/org/freedesktop/DBus/Local"),
                InterfaceName("org.freedesktop.DBus.Local"),
                "Disconnected",
                [this](const Message&)
                {
                    _delay = 250;
                    ScheduleRetry();
                    _disconnected();
                })
            );
        }

        void ScheduleRetry()
        {
            _subscriptions.clear();
            _peer.reset();
            _retry = g_timeout_add(_delay, [](gpointer data) -> gboolean
            {
                const auto watch = static_cast<UserManagerWatch*>(data)->shared_from_this();
                watch->_retry = 0;
                // Restoring the snapshot can end the session and release its watch.
                try
                {
                    watch->Connect();
                    watch->_restored();
                }
                catch (const std::exception& error)
                {
                    watch->ScheduleRetry();
                    watch->_failed(error);
                }
                return G_SOURCE_REMOVE;
            }, this);
            _delay = std::min(_delay * 2, 5000U);
        }
    };
}
