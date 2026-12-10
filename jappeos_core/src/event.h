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
#include <functional>
#include <unordered_map>
#include <cstddef>
#include <format>

#include "logger.h"

namespace JappeStudios::JappeOS::JappeOSCore
{
    template <typename... Args>
    class Event
    {
    public:
        explicit Event(std::string name = "") : _name(name.empty() ? "EventHandler" : std::move(name)) {}

        Event(const Event&) = delete;
        Event& operator=(const Event&) = delete;

        Event(Event&&) noexcept = default;
        Event& operator=(Event&&) noexcept = delete;

        using Handler = std::function<void(Args...)>;

        std::size_t Subscribe(Handler handler)
        {
            auto id = _nextId++;
            _handlers[id] = std::move(handler);
            return id;
        }

        void Unsubscribe(std::size_t id)
        {
            _handlers.erase(id);
        }

        void operator()(Args... args) const noexcept
        {
            for (auto handlers = _handlers; auto& [id, handler] : handlers)
            {
                try
                {
                    handler(args...);
                }
                catch (const std::exception& e)
                {
                    Log().Err(std::format("Event handler named `{}` threw an exception: {}", _name, e.what()));
                }
                catch (...)
                {
                    Log().Err(std::format("Event handler named `{}` threw an unknown exception.", _name));
                }
            }
        }

        void Clear()
        {
            _handlers.clear();
        }

    private:
        std::string _name;
        std::unordered_map<std::size_t, Handler> _handlers;
        std::size_t _nextId = 0;

    private:
        static Logger& Log()
        {
            static Logger instance{"Event"};
            return instance;
        }
    };
}
