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

#include "polkit_agent_listener.h"

#include <glib-unix.h>
#include <ranges>
#include <polkitagent/polkitagent.h>
#include <systemd/sd-login.h>

#include <unistd.h>
#include <system_error>
#include <utility>
#include "utils/scope_guard.h"

namespace JappeStudios::JappeOS::AuthenticationAgent
{
    namespace
    {
        struct Unref
        {
            void operator()(gpointer object) const { g_object_unref(object); }
        };

        template<typename T>
        using ObjectPtr = std::unique_ptr<T, Unref>;

        /** A task represents the listener request, not the result of an individual attempt. */
        class PolkitConversation final : public AuthenticationConversation
        {
        public:
            PolkitConversation(GTask* task, const char* cookie) :
                _task(G_TASK(g_object_ref(task))), _cookie(cookie)
            {
                if (auto* cancellable = g_task_get_cancellable(task))
                {
                    _cancelled = g_signal_connect(
                        cancellable,
                        "cancelled",
                        G_CALLBACK(+[](GCancellable*, const PolkitConversation* self)
                        {
                            self->OnCancelled();
                        }),
                        this
                    );
                }
            }

            ~PolkitConversation() override
            {
                if (_cancelled)
                    g_signal_handler_disconnect(g_task_get_cancellable(_task.get()), _cancelled);
                ResetAttempt();
            }

            void AddIdentity(PolkitIdentity* identity, AuthenticationRequest& request)
            {
                if (!POLKIT_IS_UNIX_USER(identity))
                    return;

                const std::unique_ptr<char, decltype(&g_free)> key(polkit_identity_to_string(identity), g_free);
                const auto* name = polkit_unix_user_get_name(POLKIT_UNIX_USER(identity));
                if (!key || !name || !g_utf8_validate(name, -1, nullptr))
                    return;

                if (_identities.emplace(key.get(), ObjectPtr<PolkitIdentity>(
                        POLKIT_IDENTITY(g_object_ref(identity)))).second)
                    request.identities.emplace_back(key.get(), name);
            }

            bool Start(const std::string& identity) override
            {
                ResetAttempt();
                _session.reset(polkit_agent_session_new(_identities.at(identity).get(), _cookie.c_str()));
                if (!_session)
                    return false;

                g_signal_connect(_session.get(), "request",
                    G_CALLBACK(+[](PolkitAgentSession*, const char* prompt, const gboolean echo, const PolkitConversation* self)
                    {
                        self->OnRequest(prompt, echo);
                    }), this);
                g_signal_connect(_session.get(), "show-info",
                    G_CALLBACK(+[](PolkitAgentSession*, const char* message, const PolkitConversation* self)
                    {
                        self->OnInfo(message);
                    }), this);
                g_signal_connect(_session.get(), "show-error",
                    G_CALLBACK(+[](PolkitAgentSession*, const char* message, const PolkitConversation* self)
                    {
                        self->OnError(message);
                    }), this);
                g_signal_connect(_session.get(), "completed",
                    G_CALLBACK(+[](PolkitAgentSession*, const gboolean success, PolkitConversation* self)
                    {
                        self->_running = false;
                        self->OnAttemptCompleted(success);
                    }), this);

                _running = true;
                polkit_agent_session_initiate(_session.get());
                return true;
            }

            void Respond(const char* response) override
            {
                polkit_agent_session_response(_session.get(), response);
            }

            void Finish(const AuthenticationResult result) override
            {
                if (_running)
                    ResetAttempt();

                if (result == AuthenticationResult::Cancelled)
                    g_task_return_new_error(_task.get(), POLKIT_ERROR, POLKIT_ERROR_CANCELLED, "Authentication cancelled");
                else if (result == AuthenticationResult::BackendError)
                    g_task_return_new_error(_task.get(), POLKIT_ERROR, POLKIT_ERROR_FAILED, "Cannot start authentication");
                else
                    // The privileged helper reports success directly to the authority.
                    g_task_return_boolean(_task.get(), TRUE);
            }

        private:
            ObjectPtr<GTask> _task;
            std::string _cookie;
            std::map<std::string, ObjectPtr<PolkitIdentity>> _identities;
            ObjectPtr<PolkitAgentSession> _session;
            gulong _cancelled = 0;
            bool _running = false;

            void ResetAttempt()
            {
                if (!_session) return;
                g_signal_handlers_disconnect_by_data(_session.get(), this);
                if (std::exchange(_running, false))
                    polkit_agent_session_cancel(_session.get());
                _session.reset();
            }
        };

        // Only plain fields live in GLib-allocated instance storage.
        struct JappeListener
        {
            PolkitAgentListener parent;
            AuthenticationAgent* agent;
            gchar* login;
        };

        struct JappeListenerClass
        {
            PolkitAgentListenerClass parent;
        };

        G_DEFINE_TYPE(JappeListener, jappe_listener, POLKIT_AGENT_TYPE_LISTENER)

        void Initiate(PolkitAgentListener* listener,
                      const gchar* actionId,
                      const gchar* message,
                      const gchar* iconName,
                      PolkitDetails* details,
                      const gchar* cookie,
                      GList* identities,
                      GCancellable* cancellable,
                      const GAsyncReadyCallback callback,
                      gpointer data)
        {
            const auto* self = reinterpret_cast<JappeListener*>(listener);
            const ObjectPtr<GTask> task(g_task_new(listener, cancellable, callback, data));
            g_task_set_check_cancellable(task.get(), FALSE);
            if (!self->agent || g_cancellable_is_cancelled(cancellable))
            {
                g_task_return_new_error(task.get(), POLKIT_ERROR, POLKIT_ERROR_CANCELLED, "Login session ended");
                return;
            }

            try
            {
                AuthenticationRequest request;
                request.actionId = actionId;
                request.message = message;
                request.iconName = iconName ? iconName : "";
                request.loginSessionId = self->login;

                if (details)
                {
                    auto** keys = polkit_details_get_keys(details);
                    DaemonCore::Utils::ScopeGuard guard([&] { g_strfreev(keys); });
                    for (auto** key = keys; key && *key; ++key)
                        request.details.emplace(*key, polkit_details_lookup(details, *key));
                }

                auto conversation = std::make_unique<PolkitConversation>(task.get(), cookie);
                for (const auto* item = identities; item; item = item->next)
                    conversation->AddIdentity(POLKIT_IDENTITY(item->data), request);

                if (request.identities.empty())
                {
                    g_task_return_new_error(task.get(), POLKIT_ERROR, POLKIT_ERROR_FAILED, "No usable identity");
                    return;
                }

                self->agent->AddSession(std::make_shared<AuthenticationSession>(
                    std::move(request),
                    std::move(conversation)
                ));
            }
            catch (...)
            {
                g_task_return_new_error(task.get(), POLKIT_ERROR, POLKIT_ERROR_FAILED, "Cannot create authentication session");
            }
        }

        void jappe_listener_init(JappeListener*) {}

        void jappe_listener_class_init(JappeListenerClass* klass)
        {
            klass->parent.initiate_authentication = Initiate;
            klass->parent.initiate_authentication_finish = [](PolkitAgentListener*, GAsyncResult* result, GError** error)
            {
                return g_task_propagate_boolean(G_TASK(result), error);
            };
            G_OBJECT_CLASS(klass)->finalize = [](GObject* object)
            {
                g_free(reinterpret_cast<JappeListener*>(object)->login);
                G_OBJECT_CLASS(jappe_listener_parent_class)->finalize(object);
            };
        }

        class SystemLoginMonitor final : public LoginMonitor
        {
        public:
            SystemLoginMonitor()
            {
                sd_login_monitor* monitor = nullptr;
                const int result = sd_login_monitor_new("session", &monitor);
                if (result < 0)
                    throw std::system_error(-result, std::generic_category(), "Cannot monitor login sessions");

                _monitor.reset(monitor);
                _source = g_unix_fd_add(
                    sd_login_monitor_get_fd(monitor),
                    static_cast<GIOCondition>(sd_login_monitor_get_events(monitor)),
                    [](gint, GIOCondition, gpointer data) -> gboolean
                    {
                        const auto& self = *static_cast<SystemLoginMonitor*>(data);
                        sd_login_monitor_flush(self._monitor.get());
                        self.OnChanged();
                        return G_SOURCE_CONTINUE;
                    },
                    this
                );
            }

            ~SystemLoginMonitor() override
            {
                g_source_remove(_source);
            }

            std::set<std::string> GetLogins() const override
            {
                char** ids = nullptr;
                const int count = sd_uid_get_sessions(getuid(), 0, &ids);
                if (count < 0)
                    throw std::system_error(-count, std::generic_category(), "Cannot enumerate login sessions");

                DaemonCore::Utils::ScopeGuard guard([&] { g_strfreev(ids); });

                std::set<std::string> logins;
                for (int i = 0; i < count; ++i)
                {
                    const auto* id = ids[i];

                    const auto type = Read(id, sd_session_get_type);
                    if (type != "wayland" && type != "x11")
                        continue;

                    const auto category = Read(id, sd_session_get_class);
                    if (category != "user" && category != "user-early")
                        continue;

                    const auto state = Read(id, sd_session_get_state);
                    if (state == "active" || state == "online")
                        logins.emplace(id);
                }

                return logins;
            }

        private:
            std::unique_ptr<sd_login_monitor, decltype(&sd_login_monitor_unref)> _monitor{nullptr, sd_login_monitor_unref};
            guint _source;

            static std::string Read(const char* id, int (*get)(const char*, char**))
            {
                char* value = nullptr;
                const int result = get(id, &value);

                if (result == -ENOENT || result == -ENXIO)
                    return {};

                if (result < 0)
                    throw std::system_error(-result, std::generic_category(), "Cannot read login session");

                std::unique_ptr<char, decltype(&free)> owner(value, free);
                return value;
            }
        };

        // The worker retains the GObject, never the agent. Detach it on logout
        // even if the authority has not replied to the registration call yet.
        class Registration
        {
        public:
            Registration(AuthenticationAgent& agent, const std::string& login, const uint64_t id) :
                _listener(static_cast<JappeListener*>(g_object_new(jappe_listener_get_type(), nullptr))),
                _cancellable(g_cancellable_new())
            {
                _listener->agent = &agent;
                _listener->login = g_strdup(login.c_str());

                const ObjectPtr<GTask> task(g_task_new(_listener.get(), _cancellable.get(), Registered, this));
                const auto path = "/org/jappeos/AuthenticationAgent/Login" + std::to_string(id);

                g_task_set_task_data(task.get(), g_strdup(path.c_str()), g_free);
                g_task_set_check_cancellable(task.get(), FALSE);
                g_task_run_in_thread(task.get(), Register);
            }

            ~Registration()
            {
                _listener->agent = nullptr;
                g_cancellable_cancel(_cancellable.get());

                if (_retry)
                    g_source_remove(_retry);
                if (_handle)
                    polkit_agent_listener_unregister(_handle);
            }

            DaemonCore::Utils::Event<> OnRetry;
            bool NeedsRetry() const { return _failed; }

        private:
            ObjectPtr<JappeListener> _listener;
            ObjectPtr<GCancellable> _cancellable;
            gpointer _handle = nullptr;
            guint _retry = 0;
            bool _failed = false;

            static void Register(GTask* task, gpointer source, gpointer path, GCancellable* cancellable)
            {
                auto* listener = static_cast<JappeListener*>(source);
                const ObjectPtr<PolkitSubject> subject(polkit_unix_session_new(listener->login));
                GError* error = nullptr;

                // No private context or listener thread. GDBus dispatches requests
                // on the global default context driven by DaemonCore.
                auto* handle = polkit_agent_listener_register(
                    POLKIT_AGENT_LISTENER(listener),
                    POLKIT_AGENT_REGISTER_FLAGS_NONE,
                    subject.get(),
                    static_cast<const char*>(path),
                    cancellable,
                    &error
                );

                if (handle)
                    g_task_return_pointer(task, handle, polkit_agent_listener_unregister);
                else
                    g_task_return_error(task, error);
            }

            static void Registered(GObject* source, GAsyncResult* result, gpointer data)
            {
                auto* listener = reinterpret_cast<JappeListener*>(source);
                if (!listener->agent)
                    return;

                auto& self = *static_cast<Registration*>(data);
                GError* error = nullptr;
                self._handle = g_task_propagate_pointer(G_TASK(result), &error);
                if (self._handle)
                    return;

                Log().Warn(std::format("Polkit registration for login {} failed: {}", listener->login, error->message));
                g_error_free(error);
                self._retry = g_timeout_add_seconds(5, [](gpointer data) -> gboolean
                {
                    auto& registration = *static_cast<Registration*>(data);
                    registration._retry = 0;
                    registration._failed = true;
                    registration.OnRetry();
                    return G_SOURCE_REMOVE;
                }, data);
            }

            CREATE_LOGGER("PolkitRegistration")
        };

        class PolkitListener final : public AuthenticationListener
        {
        public:
            explicit PolkitListener(std::unique_ptr<LoginMonitor> monitor) : _monitor(std::move(monitor)) {}

            void Start(AuthenticationAgent& agent) override
            {
                _agent = &agent;
                _monitor->OnChanged.Subscribe([this] { ScheduleRefresh(); });
                _watch = g_bus_watch_name(
                    G_BUS_TYPE_SYSTEM,
                    "org.freedesktop.PolicyKit1",
                    G_BUS_NAME_WATCHER_FLAGS_AUTO_START,
                    [](GDBusConnection*, const gchar*, const gchar*, gpointer data)
                    {
                        auto& self = *static_cast<PolkitListener*>(data);
                        self._available = true;
                        self.ScheduleRefresh();
                    },
                    [](GDBusConnection*, const gchar*, gpointer data)
                    {
                        auto& self = *static_cast<PolkitListener*>(data);
                        self._available = false;

                        for (const auto &login: self._registrations | std::views::keys)
                            self._agent->CancelLogin(login);

                        // Let PolkitAuthority process the owner change before unregistering.
                        // Otherwise it tries a synchronous call to the departed authority.
                        self._reset = true;
                        self.ScheduleRefresh();
                    },
                    this,
                    nullptr
                );
            }

            ~PolkitListener() override
            {
                if (_watch)
                    g_bus_unwatch_name(_watch);
                if (_refresh)
                    g_source_remove(_refresh);
            }

        private:
            AuthenticationAgent* _agent = nullptr;
            std::unique_ptr<LoginMonitor> _monitor;
            std::map<std::string, std::unique_ptr<Registration>> _registrations;
            uint64_t _nextId = 1;
            guint _watch = 0;
            guint _refresh = 0;
            bool _available = false;
            bool _reset = false;

            void ScheduleRefresh(const unsigned int delayMs = 0)
            {
                if (_refresh)
                    return;

                _refresh = g_timeout_add_full(
                    G_PRIORITY_DEFAULT_IDLE,
                    delayMs,
                    [](gpointer data) -> gboolean
                    {
                        auto& self = *static_cast<PolkitListener*>(data);
                        self._refresh = 0;
                        try
                        {
                            if (std::exchange(self._reset, false))
                                self._registrations.clear();
                            if (self._available)
                                self.Refresh();
                        }
                        catch (const std::exception& e)
                        {
                            Log().Warn(e.what());
                            self.ScheduleRefresh(5000);
                        }
                        return G_SOURCE_REMOVE;
                    },
                    this,
                    nullptr
                );
            }

            void Refresh()
            {
                const auto logins = _monitor->GetLogins();

                std::erase_if(_registrations, [&](const auto& entry)
                {
                    if (logins.contains(entry.first) && !entry.second->NeedsRetry()) return false;
                    _agent->CancelLogin(entry.first);
                    return true;
                });

                for (const auto& login : logins)
                {
                    if (_registrations.contains(login))
                        continue;

                    auto registration = std::make_unique<Registration>(*_agent, login, _nextId++);
                    registration->OnRetry.Subscribe([this] { ScheduleRefresh(); });
                    _registrations.emplace(login, std::move(registration));
                }
            }

            CREATE_LOGGER("PolkitListener")
        };
    }

    std::unique_ptr<AuthenticationListener> CreatePolkitListener(std::unique_ptr<LoginMonitor> monitor)
    {
        return std::make_unique<PolkitListener>(std::move(monitor));
    }

    std::unique_ptr<AuthenticationListener> CreatePolkitListener()
    {
        return CreatePolkitListener(std::make_unique<SystemLoginMonitor>());
    }
}
