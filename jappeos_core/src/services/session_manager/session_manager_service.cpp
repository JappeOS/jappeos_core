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

#include "session_manager_service.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fcntl.h>
#include <fstream>
#include <pwd.h>
#include <glib.h>
#include <list>
#include <linux/vt.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <sys/stat.h>

#include "../account_manager/account_manager_service.h"
#include "../installer/installer_service.h"
#include "../../utils/dbus_utils.h"
#include "../../utils/os_utils.h"
#include "../../utils/scope_guard.h"

using namespace JappeStudios::JappeOS::JappeOSCore::Utils;

namespace JappeStudios::JappeOS::JappeOSCore::Services::SessionManager
{

    SessionManagerService::SessionManagerService(ServiceManager* serviceManager, Connection* conn) :
                                                 Service(serviceManager, conn),
                                                 _object(*_conn, GetBaseObjectPath()),
                                                 _iface(_object.CreateInterface(GetBaseInterface())),
                                                 _loginManagerProxy(
                                                     *_conn,
                                                     "org.freedesktop.login1",
                                                     ObjectPath("/org/freedesktop/login1"),
                                                     InterfaceName("org.freedesktop.login1.Manager")
                                                 )
    {
        _iface.RegisterMethod("CreateSession",        [&](const auto& m) { OnCreateSession(m); });
        _iface.RegisterMethod("StopSession",          [&](const auto& m) { OnStopSession(m); });
        _iface.RegisterMethod("ListSessions",         [&](const auto& m) { OnListSessions(m); });
        _iface.RegisterMethod("GetSessionID",         [&](const auto& m) { OnGetSessionID(m); });
        _iface.RegisterMethod("LockSession",          [&](const auto& m) { OnLockSession(m); });
        _iface.RegisterMethod("UnlockSession",        [&](const auto& m) { OnUnlockSession(m); });
        _iface.RegisterMethod("ConfirmSessionLocked", [&](const auto& m) { OnConfirmSessionLocked(m); });
        _iface.RegisterMethod("IsSessionLocked",      [&](const auto& m) { OnIsSessionLocked(m); });

        _isLiveEnvironment = OsUtils::IsLiveOrInstallationEnvironment();
        g_idle_add(
            [](gpointer data)
            {
                auto* userdata = static_cast<SessionManagerService*>(data);
                try
                {
                    userdata->CreateLoginSession();
                    //ActivateTTY(1);
                }
                catch (const std::exception& e)
                {
                    Log().Crit(std::string("Failed to create login session: ") + e.what());
                }
                return G_SOURCE_REMOVE;
            },
            this
        );

        _subPrepareForSleep = std::make_unique<SignalSubscription>(
            _loginManagerProxy.SubscribeSignal(
                "PrepareForSleep",
                [&](const Message& message) { HandlePrepareForSleep(message); }
            )
        );
        PrepareForSleep(false);
    }

    SessionManagerService::~SessionManagerService()
    {
        // Stop all sessions
        for (auto &sess: _sessions | std::views::values)
        {
            try
            {
                TerminateUserSessionProcesses(sess.id);
            }
            catch (const std::exception& e)
            {
                // Continue cleanup anyway, but client will know something went wrong
                Log().Warn(std::format(
                    "Failed to terminate processes for session `{}`: {}",
                    sess.id,
                    e.what()
                ));
            }

            try
            {
                TerminatePAMForSession(sess);
            }
            catch (const std::exception& e)
            {
                Log().Warn(std::format(
                    "Failed to terminate PAM for session `{}`: {}",
                    sess.id,
                    e.what()
                ));
            }
        }

        _activePAMHandles.clear();
        for (auto& [id, session] : _sessions)
            if (session.installerSource)
                g_source_remove(session.installerSource);
        _sessions.clear();
        _greeterSessionID = {};
        _isGreeterActive = false;
    }

    bool SessionManagerService::IsManagedUserSession(uid_t uid) const
    {
        return std::ranges::any_of(_sessions, [&](auto const& e){ return e.second.uid == uid; });
    }

    bool SessionManagerService::IsPrivilegedClientProcess(const pid_t pid, const bool allowChildProcesses) const
    {
        if (allowChildProcesses)
        {
            Log().Warn(
                "Use of potentially unsafe option 'allowChildProcesses' on 'IsPrivilegedClientProcess'!"
            );
        }

        return std::ranges::any_of(_sessions, [&](auto const& e)
        {
            auto const& privilegedPids = e.second.privilegedClientProcesses;

            if (std::ranges::find(privilegedPids, pid) != privilegedPids.end())
                return true;

            if (allowChildProcesses)
            {
                auto maybeParent = GetParentPid(pid);
                if (maybeParent && std::ranges::find(privilegedPids, *maybeParent) != privilegedPids.end())
                    return true;
            }

            return false;
        });
    }

    // TODO: Polkit
    void SessionManagerService::SharedPolicy(const Message& message) const
    {
        const auto sender = message.GetSender();
        const auto senderUid = _conn->GetUnixUser(sender);
        const pid_t senderPid = Utils::DBusUtils::GetSenderPID(_rawConn, message.GetRawMessage());

        if (!IsManagedUserSession(senderUid))
        {
            throw DBusException(DBUS_ERROR_ACCESS_DENIED, "Unknown user");
        }

        if (!IsPrivilegedClientProcess(senderPid, true))
        {
            throw DBusException(DBUS_ERROR_ACCESS_DENIED, "Unauthorized process");
        }
    }

    void SessionManagerService::OnCreateSession(const Message& message)
    {
        SharedPolicy(message);
        const auto [username, password] = message.GetArgs<std::string, std::string>();
        if (username.empty())
        {
            throw DBusException(
                DBUS_ERROR_INVALID_ARGS,
                "Missing username"
            );
        }

        const auto sender = message.GetSender();
        const auto senderUid = _conn->GetUnixUser(sender);
        if (senderUid != 0 && !IsGreeter(senderUid))
        {
            Log().Warn("Unauthorized CreateSession attempt by UID " + std::to_string(senderUid));
            throw DBusException(
                DBUS_ERROR_ACCESS_DENIED,
                "Only greeter may call CreateSession"
            );
        }

        std::string sessionId;
        uid_t uid;
        std::string seat;
        CreateSession(username, password, sessionId, uid, seat, false);

        auto reply = Message::CreateMethodReturn(message);
        reply.SetArgs(sessionId, static_cast<uint32_t>(uid), seat);
        reply.Send(*_conn);
    }

    void SessionManagerService::OnStopSession(const Message& message)
    {
        SharedPolicy(message);

        const auto [sessionId] = message.GetArgs<std::string>();
        const auto sender = message.GetSender();
        const auto senderUid = _conn->GetUnixUser(sender);
        const SessionInfo* session = nullptr;

        if (sessionId.empty())
        {
            /*const auto sender = message.GetSender();
            const auto senderUid = _conn->GetUnixUser(sender);
            const passwd* pw = getpwuid(senderUid);
            if (!pw)
            {
                throw DBusException(
                    DBUS_ERROR_INVALID_ARGS,
                    "Missing sessionId"
                );
            }

            const char* username = pw->pw_name;
            for (const auto& [key, value] : _sessions)
            {
                if (value.username == username)
                {
                    session = &value;
                    break;
                }
            }*/

            for (const auto& [key, value] : _sessions)
            {
                if (value.uid != senderUid) continue;
                session = &value;
                break;
            }

            if (!session)
            {
                throw DBusException(
                    DBUS_ERROR_INVALID_ARGS,
                    "Invalid session"
                );
            }
        }
        else
        {
            const auto it = _sessions.find(sessionId);
            if (it == _sessions.end())
            {
                throw DBusException(
                    DBUS_ERROR_INVALID_ARGS,
                    "No such session"
                );
            }
            session = &it->second;
        }

        if (senderUid != session->uid /*&& !PolkitAuthorizeStop(senderUid, sessionId)*/)
        {
            Log().Warn("Unauthorized StopSession attempt by UID " + std::to_string(senderUid)
                         + " for session " + sessionId);

            throw DBusException(
                DBUS_ERROR_ACCESS_DENIED,
                "Not authorized"
            );
        }

        StopSession(session->id);
        Message::CreateMethodReturn(message).Send(*_conn);
    }

    void SessionManagerService::OnListSessions(const Message& message) const
    {
        SharedPolicy(message);

        std::vector<std::tuple<
            std::string,
            std::string,
            uint32_t,
            std::string,
            std::string>> list{};

        for (const auto&[id, sessInfo] : _sessions)
        {
            const std::string& sessionId = id;
            const SessionInfo& s = sessInfo;

            const char* sid = sessionId.c_str();
            const char* user = s.username.c_str();
            dbus_uint32_t uid = s.uid;
            const char* seat = s.seat.c_str();
            const char* scope = s.scopeName.c_str();

            list.push_back(std::make_tuple(
                sid,
                user,
                uid,
                seat,
                scope
            ));
        }

        auto reply = Message::CreateMethodReturn(message);
        reply.SetArgs(list);
        reply.Send(*_conn);
    }

    void SessionManagerService::OnGetSessionID(const Message& message) const
    {
        SharedPolicy(message);

        const auto sender = message.GetSender();
        const auto senderUid = _conn->GetUnixUser(sender);
        const SessionInfo* session = nullptr;

        for (const auto &value: _sessions | std::views::values)
        {
            if (value.uid != senderUid) continue;
            session = &value;
            break;
        }

        if (!session)
        {
            throw DBusException(
                DBUS_ERROR_INVALID_ARGS,
                "Invalid session"
            );
        }

        auto reply = Message::CreateMethodReturn(message);
        reply.SetArgs(session->id);
        reply.Send(*_conn);
    }

    void SessionManagerService::OnLockSession(const Message& message)
    {
        SharedPolicy(message);

        const auto [sessionId] = message.GetArgs<std::string>();
        const auto sender = message.GetSender();
        const auto senderUid = _conn->GetUnixUser(sender);

        const auto it = _sessions.find(sessionId);
        if (it == _sessions.end())
        {
            throw DBusException(
                DBUS_ERROR_INVALID_ARGS,
                "No such session"
            );
        }

        auto& session = it->second;

        if (senderUid != session.uid)
        {
            throw DBusException(
                DBUS_ERROR_ACCESS_DENIED,
                "Session is not owned by this user"
            );
        }

        LockSession(session);
        Message::CreateMethodReturn(message).Send(*_conn);
    }

    void SessionManagerService::OnUnlockSession(const Message& message)
    {
        SharedPolicy(message);

        const auto [sessionId, password] = message.GetArgs<std::string, std::string>();
        const auto sender = message.GetSender();
        const auto senderUid = _conn->GetUnixUser(sender);

        const auto it = _sessions.find(sessionId);
        if (it == _sessions.end())
        {
            throw DBusException(
                DBUS_ERROR_INVALID_ARGS,
                "No such session"
            );
        }

        auto& session = it->second;

        if (senderUid != session.uid)
        {
            throw DBusException(
                DBUS_ERROR_ACCESS_DENIED,
                "Session is not owned by this user"
            );
        }

        UnlockSession(session, password);
        Message::CreateMethodReturn(message).Send(*_conn);
    }

    void SessionManagerService::OnConfirmSessionLocked(const Message& message)
    {
        SharedPolicy(message);

        const auto [sessionId, requestId] = message.GetArgs<std::string, uint32_t>();
        const auto sender = message.GetSender();
        const auto senderUid = _conn->GetUnixUser(sender);

        const auto it = _sessions.find(sessionId);
        if (it == _sessions.end())
        {
            throw DBusException(
                DBUS_ERROR_INVALID_ARGS,
                "No such session"
            );
        }

        auto& session = it->second;

        if (senderUid != session.uid)
        {
            throw DBusException(
                DBUS_ERROR_ACCESS_DENIED,
                "Session is not owned by this user"
            );
        }

        if (!session.isLocked)
        {
            throw DBusException(
                DBUS_ERROR_FAILED,
                "Session is not locked"
            );
        }

        if (session.confirmLockedTransactionId != requestId)
        {
            // This happens when the session was unlocked and locked again,
            // inbetween a LockSession call, and a ConfirmSessionLocked call.
            // The session can not be wrongfully marked as confirmed-locked,
            // because late calls to ConfirmSessionLocked based on an out-of-date
            // LockSession call will fail.
            throw DBusException(
                DBUS_ERROR_FAILED,
                "Stale session locked confirmation, session already unlocked inbetween"
            );
        }

        SetSessionConfirmedLocked(session);
        Message::CreateMethodReturn(message).Send(*_conn);
    }

    void SessionManagerService::OnIsSessionLocked(const Message& message)
    {
        SharedPolicy(message);

        const auto [sessionId] = message.GetArgs<std::string>();
        const auto it = _sessions.find(sessionId);
        if (it == _sessions.end())
        {
            throw DBusException(
                DBUS_ERROR_INVALID_ARGS,
                "No such session"
            );
        }

        const auto session = &it->second;
        auto reply = Message::CreateMethodReturn(message);
        reply.SetArgs(session->isLocked);
        reply.Send(*_conn);
    }

    void SessionManagerService::EmitSessionLocked(const std::string& sessionId, const uint32_t lockRequestId) const
    {
        auto signal = Message::CreateSignal(
            _object.GetPath(),
            _iface.GetName(),
            "SessionLocked"
        );
        signal.SetArgs(sessionId, lockRequestId);
        signal.Send(*_conn);
    }

    void SessionManagerService::EmitSessionUnlocked(const std::string& sessionId) const
    {
        auto signal = Message::CreateSignal(
            _object.GetPath(),
            _iface.GetName(),
            "SessionUnlocked"
        );
        signal.SetArgs(sessionId);
        signal.Send(*_conn);
    }

    void SessionManagerService::HandlePrepareForSleep(const Message& message)
    {
        const auto [goingToSleep] = message.GetArgs<bool>();
        PrepareForSleep(goingToSleep);
    }

    void SessionManagerService::PrepareForSleep(const bool goingToSleep)
    {
        _goingToSleep = goingToSleep;

        if (_subSleepAllSessionsConfirmedLocked.has_value())
        {
            _onAllSessionsConfirmedLocked.Unsubscribe(_subSleepAllSessionsConfirmedLocked.value());
            _subSleepAllSessionsConfirmedLocked = std::nullopt;
        }

        if (goingToSleep)
        {
            // When going to sleep, lock all sessions.
            for (auto &session: _sessions | std::views::values)
            {
                if (session.isGreeter || session.isLocked)
                    continue;

                try
                {
                    LockSession(session);
                }
                catch (const std::exception& e)
                {
                    Log().Notice(
                        std::format("Failed to lock session `{}` while suspending: {}", session.id, e.what())
                    );
                }
            }

            // All sessions are confirmed-locked now. Release the inhibitor lock to let sleep proceed.
            if (AllSessionsConfirmedLocked())
            {
                _suspendInhibitFd = UnixFd{};
                return;
            }

            // Not all sessions are currently locked. Release the inhibitor lock when all are confirmed to be locked.
            // If a session cannot be confirmed to be locked in time, it will reach its timeout and the event
            // below will fire anyway.
            // The event could never fire if a session somehow unlocks while going to sleep (prevented in UnlockSession),
            // or if locking the session fails. If the event is not unsubscribed from its handler, the unsubscription
            // happens at the top of this (PrepareForSleep) method anyway.
            _subSleepAllSessionsConfirmedLocked = _onAllSessionsConfirmedLocked.Subscribe([&]
            {
                if (!_subSleepAllSessionsConfirmedLocked.has_value())
                    return;

                ScopeGuard unsubGuard([&]
                {
                    _onAllSessionsConfirmedLocked.Unsubscribe(_subSleepAllSessionsConfirmedLocked.value());
                    _subSleepAllSessionsConfirmedLocked = std::nullopt;
                });

                if (_goingToSleep)
                    _suspendInhibitFd = UnixFd{};
            });

            return;
        }

        auto [fd] = _loginManagerProxy.CallMethod<UnixFd>(
            "Inhibit",
            std::string("sleep"),
            std::string("JappeOS Core"),
            std::string("Session locking"),
            std::string("delay")
        );

        _suspendInhibitFd = std::move(fd); // <-- releases old lock
    }

    void SessionManagerService::CreateLoginSession()
    {
        if (_isGreeterActive)
        {
            Log().Notice("Tried to spawn greeter while greeter was already active");
            return;
        }

        if (TryAutologinSession())
        {
            return;
        }

        // Live media has no useful greeter fallback. Do not repeatedly recreate
        // a failed desktop and activate its VT, making console recovery impossible.
        if (_isLiveEnvironment)
        {
            Log().Err("Live desktop ended or failed to start; automatic login will not be retried. "
                      "Returning to TTY1. Inspect journalctl -b before restarting jappeos_core.");
            const int ttyFd = ActivateTTY(1);
            if (ttyFd < 0)
                Log().Warn("Could not activate recovery TTY1");
            else
                close(ttyFd);
            return;
        }

        std::string sessionId;
        std::string _0;
        uid_t _1;
        CreateSession(JOS_GREETER_USER, "", sessionId, _1, _0, true);

        _greeterSessionID = sessionId;
        _isGreeterActive = true;
        Log().Info("Greeter session initialized successfully");
    }

    void SessionManagerService::StopLoginSession()
    {
        if (!_isGreeterActive)
        {
            Log().Notice("StopLoginSession called but greeter is not active");
            return;
        }

        StopSession(_greeterSessionID);
        _greeterSessionID = {};
        _isGreeterActive = false;
        Log().Info("Greeter session stopped successfully");
    }

    void SessionManagerService::CreateSession(const std::string& username,
                                              const std::string& password,
                                              std::string& outSessionId,
                                              uid_t& outUid,
                                              std::string& outSeat,
                                              const bool isLoginSession,
                                              const char* pamServiceOverride)
    {
        // --- 1) Lookup UID ---
        const passwd* pwd = getpwnam(username.c_str());
        if (!pwd)
        {
            Log().Err("CreateSession: unknown user: " + username);
            throw DBusException(DBUS_ERROR_FAILED, "Unknown user");
        }
        const uid_t uid = pwd->pw_uid;

        // --- 2) PAM Authentication ---
        int controlFd = -1;
        pid_t leaderPid = 0;
        int vtNumber = 0;
        auto cleanupPam = [&]()
        {
            // Always close the control FD if open
            if (controlFd >= 0)
            {
                constexpr char shutdown = '1';
                write(controlFd, &shutdown, 1);
                usleep(10000); // TODO PERFORMANCE: DO NOT SLEEP
                close(controlFd);
                controlFd = -1;
            }

            // Kill child process if still running
            if (leaderPid > 0)
            {
                // Wait for graceful exit (with timeout)
                int status;
                pid_t result = waitpid(leaderPid, &status, WNOHANG);
                if (result == 0)
                {
                    // Child didn't exit quickly, wait a bit longer
                    usleep(100000); // 100ms grace period
                    result = waitpid(leaderPid, &status, WNOHANG);

                    if (result == 0)
                    {
                        // Force kill if still alive
                        kill(leaderPid, SIGKILL);
                        waitpid(leaderPid, nullptr, 0);
                    }
                }
                leaderPid = 0;
            }
        };

        ScopeGuard guard0(cleanupPam);

        try
        {
            const char* pamService = pamServiceOverride
                ? pamServiceOverride
                : isLoginSession ? PAM_SERVICE_GREETER : PAM_SERVICE_LOGIN;

            AuthenticateAndOpenPAMSession(
                pamService,
                username,
                password,
                controlFd,
                leaderPid,
                vtNumber
            );
        }
        catch (const std::exception& e)
        {
            Log().Notice(std::format("AuthenticateAndOpenPAMSession failed for `{}`: {}", username, e.what()));
            throw DBusException(DBUS_ERROR_AUTH_FAILED, "Authentication failed");
        }

        // --- 3) Session ID ---
        ObjectPath objectPath;
        const std::string sessionId = QueryLogindSessionForPid(leaderPid, objectPath);
        if (sessionId.empty())
        {
            Log().Err("No logind session found for user UID: " + std::to_string(uid));
            throw DBusException(DBUS_ERROR_FAILED, "Could not determine session ID");
        }

        if (_sessions.contains(sessionId))
        {
            Log().Err("Duplicate sessionId detected: " + sessionId);
            throw DBusException(DBUS_ERROR_FAILED, "Duplicate session ID");
        }

        // --- 4) Query seat ---
        std::string seat = QueryLogindSeatForSession(sessionId, objectPath);
        if (seat.empty())
        {
            Log().Warn("No seat found for session: " + sessionId);
            seat = "seat0"; // safe fallback
        }

        // --- 5) Register session ---
        // Register before starting units so failures can unwind both services and PAM.
        _sessions[sessionId] = {
            .id = sessionId,
            .username = username,
            .scopeName = "session@" + sessionId + ".service",
            .uid = uid,
            .leaderPid = leaderPid,
            .controlFd = controlFd,
            .seat = seat,
            .vtNumber = vtNumber,
            .privilegedClientProcesses = {},
            .isGreeter = isLoginSession
        };

        ScopeGuard guard1([&]
        {
            try
            {
                TerminateUserSessionProcesses(sessionId);
            }
            catch (const std::exception& e)
            {
                Log().Warn(e.what());
            }

            _sessions.erase(sessionId);
        });

        // --- 6) Connect user manager and spawn processes ---
        ConnectUserManager(sessionId);
        std::string serviceName;
        SpawnUserSessionProcesses(isLoginSession, username, sessionId, seat, serviceName);
        SubscribeToSessionSignals(sessionId, serviceName);

        // --- 7) Schedule VT switch and login session stop ---
        try
        {
            ActivateLogindSession(sessionId, seat);
        }
        catch (const std::exception& e)
        {
            Log().Err(std::format(
                "Failed to activate logind session for user `{}`: {}",
                username,
                e.what()
            ));
        }

        if (!isLoginSession)
        {
            try
            {
                StopLoginSession();
            }
            catch (const std::exception& e)
            {
                Log().Err(std::format(
                    "Failed to stop login session when starting session for user `{}`: {}",
                    username,
                    e.what()
                ));
            }
        }

        // --- 8) Return data ---
        outSessionId = sessionId;
        outUid = uid;
        outSeat = seat;
        Log().Info("Created session `" + sessionId + "` for user `" + username + "`.");
        controlFd = -1; // Ownership passes to SessionInfo only after successful startup.
        guard0.Dismiss();
        guard1.Dismiss();
    }

    void SessionManagerService::StopSession(std::string sessionId)
    {
        const auto it = _sessions.find(sessionId);
        if (it == _sessions.end())
        {
            throw DBusException(
                DBUS_ERROR_INVALID_ARGS,
                "No such session"
            );
        }

        auto& session = it->second;
        const auto username = session.username;
        if (session.installerSource)
            g_source_remove(session.installerSource);
        session.installerSource = 0;

        const bool isLoginSession = it->first == _greeterSessionID;

        try
        {
            TerminateUserSessionProcesses(sessionId);
        }
        catch (const std::exception& e)
        {
            // Continue cleanup anyway, but client will know something went wrong
            Log().Warn(std::format(
                "Failed to terminate processes for session `{}`: {}",
                sessionId,
                e.what()
            ));
        }

        try
        {
            TerminatePAMForSession(session);
        }
        catch (const std::exception& e)
        {
            Log().Warn(std::format(
                "Failed to terminate PAM for session `{}`: {}",
                sessionId,
                e.what()
            ));
        }

        if (session.confirmLockedTask != 0)
            g_source_remove(session.confirmLockedTask);

        _sessions.erase(sessionId);

        // TODO: Switch to other session or greeter when logged out, if there are no sessions, just create a login session
        if (!isLoginSession && !_isGreeterActive)
        {
            if (_sessions.empty())
            {
                try
                {
                    CreateLoginSession();
                }
                catch (const std::exception& e)
                {
                    Log().Warn(std::format(
                        "Failed to spawn greeter after stopping session `{}`: {}",
                        sessionId,
                        e.what()
                    ));
                }
            }
            else
            {
                const auto& target = _sessions.begin();
                ActivateLogindSession(target->second.id, target->second.seat);
            }
        }

        Log().Info("Stopped session `" + sessionId + "` of user `" + username + "`.");
    }

    bool SessionManagerService::TryAutologinSession()
    {
        // Autologin is a startup policy, not a session restart policy. Set this
        // before creation so both synchronous and asynchronous failures consume it.
        if (_autologinAttempted)
            return false;
        _autologinAttempted = true;

        try
        {
            // TODO: This is a temp-fix because AccountManager tries to create a GDM config file when enabling autologin.
            // TODO: That is why we don't rely on autologin here, since we cannot use it. We need to handle it ourselves inside
            // TODO: our account service later on. But for now, check if we're in a live-env and create session here.
            // TODO: The "AutomaticLogin" path after this if-statement will most likely never run for now.
            if (_isLiveEnvironment)
            {
                std::string sessionId;
                uid_t uid;
                std::string seat;
                CreateSession(
                    JOS_LIVE_USER_NAME,
                    "",
                    sessionId,
                    uid,
                    seat,
                    false,
                    PAM_SERVICE_LOGIN_NOPASSWORD
                );
                return true;
            }

            const auto accountService = _serviceManager->Get<AccountManager::AccountManagerService>();

            if (accountService == nullptr)
                throw std::runtime_error("Account service is not available");

            const auto users = accountService->ListUsers();
            std::optional<ObjectPath> selectedUser = std::nullopt;
            for (const auto& user : users)
            {
                const auto autologin = accountService->GetUserProperty<bool>(user, "AutomaticLogin");
                if (!autologin)
                    continue;
                selectedUser = user;
            }

            if (!selectedUser.has_value())
                return false;

            const auto username = accountService->GetUserProperty<std::string>(selectedUser.value(), "UserName");

            std::string sessionId;
            uid_t uid;
            std::string seat;
            CreateSession(username, "", sessionId, uid, seat, false, PAM_SERVICE_LOGIN_NOPASSWORD);
        }
        catch (const std::exception& e)
        {
            Log().Err(std::format("Automatic login failed: {}", e.what()));
            return false;
        }

        return true;
    }

    void SessionManagerService::LockSession(SessionInfo& session)
    {
        if (session.isLocked)
        {
            throw DBusException(
                DBUS_ERROR_FAILED,
                "The session is already locked"
            );
        }

        if (session.isGreeter)
        {
            throw DBusException(
                DBUS_ERROR_FAILED,
                "A greeter session cannot be locked"
            );
        }

        _loginManagerProxy.CallMethodNoReply(
            "LockSession",
            session.id
        );

        session.isLocked = true;
        session.isConfirmedLocked = false;

        const auto inhibitDelayMsec = _loginManagerProxy.GetProperty<uint64_t>("InhibitDelayMaxUSec") / 1000;
        const auto timeout = std::clamp<uint64_t>(inhibitDelayMsec - 1000, 1000, DBUS_DEFAULT_SAFE_TIMEOUT);

        struct UserData { SessionManagerService* service; SessionInfo& session; };

        // If the shell does not send us a confirmation of the display being locked and secured,
        // we will need to mark it confirmed-locked anyway, after a timeout.
        session.confirmLockedTask = g_timeout_add_full(
            G_PRIORITY_DEFAULT,
            timeout,
            [](gpointer data) -> gboolean
            {
                const auto* userData = static_cast<UserData*>(data);
                Log().Warn(std::format("Session `{}`: shell did not confirm locked display in time.", userData->session.id));
                userData->service->SetSessionConfirmedLocked(userData->session);
                return G_SOURCE_REMOVE;
            },
            new UserData{ .service = this, .session = session },
            [](gpointer data)
            {
                const auto* userData = static_cast<UserData*>(data);
                userData->session.confirmLockedTask = 0;
                delete userData;
            }
        );

        Log().Info("Locked session `" + session.id + "` for user `" + session.username + "`.");

        try
        {
            EmitSessionLocked(session.id, ++session.confirmLockedTransactionId);
        }
        catch (...)
        {
            Log().Notice("EmitSessionLocked failed for session `" + session.id + "`.");
        }
    }

    void SessionManagerService::UnlockSession(SessionInfo& session, const std::string& password)
    {
        if (!session.isLocked)
        {
            throw DBusException(
                DBUS_ERROR_FAILED,
                "The session is already unlocked"
            );
        }

        if (session.isGreeter)
        {
            throw DBusException(
                DBUS_ERROR_FAILED,
                "A greeter session cannot be unlocked"
            );
        }

        if (_goingToSleep)
        {
            throw DBusException(
                DBUS_ERROR_FAILED,
                "Session cannot be unlocked while going to sleep"
            );
        }

        if (!AuthenticateUser(PAM_SERVICE_UNLOCK, session.username, password))
        {
            Log().Notice(std::format("AuthenticateUser failed for `{}`.", session.username));
            throw DBusException(DBUS_ERROR_ACCESS_DENIED, "Authentication failed");
        }

        _loginManagerProxy.CallMethodNoReply(
            "UnlockSession",
            session.id
        );

        session.isLocked = false;
        session.isConfirmedLocked = false;
        if (session.confirmLockedTask != 0)
            g_source_remove(session.confirmLockedTask);

        Log().Info("Unlocked session `" + session.id + "` for user `" + session.username + "`.");

        try
        {
            EmitSessionUnlocked(session.id);
        }
        catch (...)
        {
            Log().Notice("EmitSessionUnlocked failed for session `" + session.id + "`.");
        }
    }

    void SessionManagerService::SetSessionConfirmedLocked(SessionInfo& session)
    {
        if (!session.isLocked)
            return;

        session.isConfirmedLocked = true;
        if (session.confirmLockedTask != 0)
            g_source_remove(session.confirmLockedTask);

        Log().Info(std::format("Session `{}` is confirmed to be locked by its shell.", session.id));

        if (AllSessionsConfirmedLocked())
        {
            Log().Info("All sessions are confirmed to be locked by their shell.");
            try
            {
                _onAllSessionsConfirmedLocked();
            }
            catch (std::exception& e)
            {
                Log().Err(std::format("Failure while handling event _onAllSessionsConfirmedLocked: {}", e.what()));
            }
        }
    }

    bool SessionManagerService::AllSessionsConfirmedLocked()
    {
        bool allLocked = true;
        for (const auto &sess: _sessions | std::views::values)
        {
            if (sess.isGreeter || sess.isConfirmedLocked)
                continue;
            allLocked = false;
            break;
        }
        return allLocked;
    }

    void SessionManagerService::AuthenticateAndOpenPAMSession(const std::string& service,
                                                              const std::string& username,
                                                              const std::string& password,
                                                              int& outControlFd,
                                                              pid_t& outChildPid,
                                                              int& outVTNumber)
    {
        pam_conv conv;
        PamConversationCtx convctx{password};
        conv.conv = &PAMConversation;
        conv.appdata_ptr = &convctx;

        const int tty_num = FindFreeTTY();
        const std::string ttyPath = tty_num > 0
            ? "/dev/tty" + std::to_string(tty_num)
            : "/dev/tty1";

        int status_pipe[2];  // Status communication
        int control_pipe[2]; // Shutdown signaling

        if (pipe(status_pipe) == -1 || pipe(control_pipe) == -1)
        {
            throw std::runtime_error("Failed to create pipes for session management");
        }

        const pid_t pid = fork();
        if (pid == -1)
        {
            close(status_pipe[0]); close(status_pipe[1]);
            close(control_pipe[0]); close(control_pipe[1]);
            throw std::runtime_error("fork() failed");
        }

        if (pid == 0)
        {
            // CHILD PROCESS (Session Leader)

            // This helper never execs, so FD_CLOEXEC cannot release its inherited
            // inhibitor. Only the parent should hold it until PrepareForSleep.
            _suspendInhibitFd = UnixFd{};

            close(status_pipe[0]);   // Close read end of status pipe
            close(control_pipe[1]);  // Close write end of control pipe

            pam_handle_t* pamh = nullptr;
            int retval;
            char status = '0';

            // Initialize PAM in child
            retval = pam_start(service.c_str(), username.c_str(), &conv, &pamh);
            if (retval != PAM_SUCCESS)
            {
                write(status_pipe[1], &status, 1);
                close(status_pipe[1]);
                close(control_pipe[0]);
                _exit(1);
            }

            // Set PAM items
            pam_set_item(pamh, PAM_RUSER, username.c_str());
            pam_set_item(pamh, PAM_TTY, ttyPath.c_str());

            // Authenticate and handle account management
            retval = AuthenticatePAM(pamh);
            if (retval != PAM_SUCCESS)
            {
                write(status_pipe[1], &status, 1);
                close(status_pipe[1]);
                close(control_pipe[0]);
                pam_end(pamh, retval);
                _exit(1);
            }

            // Switch TTY
            int ttyfd = ActivateTTY(tty_num);
            if (ttyfd < 0)
            {
                write(status_pipe[1], &status, 1);
                close(status_pipe[1]);
                close(control_pipe[0]);
                pam_end(pamh, retval);
                _exit(1);
            }

            // Set environment
            pam_putenv(pamh, "XDG_SESSION_TYPE=wayland");
            pam_putenv(pamh, ("XDG_VTNR=" + std::to_string(tty_num)).c_str());

            // Open session (creates logind session)
            retval = pam_open_session(pamh, 0);
            if (retval != PAM_SUCCESS)
            {
                write(status_pipe[1], &status, 1);
                close(status_pipe[1]);
                close(control_pipe[0]);
                pam_end(pamh, retval);
                close(ttyfd);
                _exit(1);
            }

            // Success! Notify parent
            status = '1';
            write(status_pipe[1], &status, 1);
            close(status_pipe[1]);

            // Wait for shutdown signal from parent
            char shutdown_signal;
            read(control_pipe[0], &shutdown_signal, 1);
            close(control_pipe[0]);

            // Clean up PAM session
            pam_close_session(pamh, 0);
            pam_end(pamh, PAM_SUCCESS);
            close(ttyfd);

            _exit(0);
        }

        // PARENT PROCESS
        close(status_pipe[1]);   // Close write end of status pipe
        close(control_pipe[0]);  // Close read end of control pipe

        // Wait for child to complete PAM setup
        char status;
        const ssize_t bytes_read = read(status_pipe[0], &status, 1);
        close(status_pipe[0]);

        if (bytes_read != 1 || status != '1')
        {
            // Child failed - clean up
            close(control_pipe[1]);
            kill(pid, SIGKILL);
            waitpid(pid, nullptr, 0);
            explicit_bzero(convctx.password.data(), convctx.password.size());
            throw std::runtime_error("Child process failed to create PAM session");
        }

        // Store the control pipe for later use
        outControlFd = control_pipe[1];
        outChildPid = pid;
        outVTNumber = tty_num;

        explicit_bzero(convctx.password.data(), convctx.password.size());
    }

    int SessionManagerService::AuthenticatePAM(pam_handle_t* pamh)
    {
        int retval = pam_authenticate(pamh, 0);
        if (retval != PAM_SUCCESS)
            return retval;

        retval = pam_acct_mgmt(pamh, 0);
        return retval;
    }

    bool SessionManagerService::AuthenticateUser(const std::string& service,
                                                 const std::string& username,
                                                 const std::string& password)
    {
        pam_conv conv{};
        PamConversationCtx convctx{password};

        conv.conv = &PAMConversation;
        conv.appdata_ptr = &convctx;

        pam_handle_t* pamh = nullptr;

        int retval = pam_start(
            service.c_str(),
            username.c_str(),
            &conv,
            &pamh
        );

        if (retval == PAM_SUCCESS)
        {
            retval = AuthenticatePAM(pamh);
            pam_end(pamh, retval);
        }

        explicit_bzero(
            convctx.password.data(),
            convctx.password.size()
        );

        return retval == PAM_SUCCESS;
    }

    void SessionManagerService::ConnectUserManager(const std::string& sessionId)
    {
        auto& session = _sessions.at(sessionId);

        // pam_systemd starts user@UID.service before pam_open_session returns.
        // Use the manager's authenticated private peer socket: a user's session
        // bus need not accept connections from root.
        session.manager = std::make_shared<UserManagerWatch>(
            "unix:path=/run/user/" + std::to_string(session.uid) + "/systemd/private",
            [this, sessionId]
            {
                _sessions.at(sessionId).privilegedClientProcesses.clear();
                Log().Warn("User manager disconnected, reconnecting for session " + sessionId);
            },
            [this, sessionId] { RestoreUserManager(sessionId); },
            [this, sessionId](const std::exception& error)
            {
                const auto it = _sessions.find(sessionId);
                if (it == _sessions.end())
                    return;

                it->second.privilegedClientProcesses.clear();
                Log().Warn("Retrying user manager connection for session " + sessionId + ": " + error.what());
            }
        );

        WatchManagerJobs(sessionId);
    }

    void SessionManagerService::WatchManagerJobs(const std::string& sessionId)
    {
        // systemd subscribes private peer connections automatically.
        auto& manager = *_sessions.at(sessionId).manager;
        manager.Watch(manager.GetConnection().SubscribeSignal(
            "org.freedesktop.systemd1",
            ObjectPath("/org/freedesktop/systemd1"),
            InterfaceName("org.freedesktop.systemd1.Manager"),
            "JobRemoved",
            [this, sessionId](const Message& message) { HandleSessionJobRemoved(sessionId, message); }
        ));
    }

    void SessionManagerService::RestoreUserManager(const std::string& sessionId)
    {
        auto& session = _sessions.at(sessionId);
        WatchManagerJobs(sessionId);
        try
        {
            // Resolve the existing unit again. Never replay StartTransientUnit.
            SubscribeToSessionSignals(sessionId, session.scopeName);
            if (!_sessions.contains(sessionId))
                return;

            Log().Info("Restored user manager monitoring for session " + sessionId);
            if (!session.starting)
                return;

            // JobRemoved may have been lost during re-exec. Retain pending jobs
            // and verify the units of completed jobs before advancing startup.
            const Proxy manager(
                session.manager->GetConnection(),
                "org.freedesktop.systemd1",
                ObjectPath("/org/freedesktop/systemd1"),
                InterfaceName("org.freedesktop.systemd1.Manager")
            );

            using Job = std::tuple<uint32_t, std::string, std::string, std::string, ObjectPath, ObjectPath>;
            const auto [jobs] = manager.CallMethod<std::vector<Job>>("ListJobs");
            for (auto it = session.startJobs.begin(); it != session.startJobs.end();)
            {
                if (std::ranges::any_of(
                    jobs, [&](const Job& job)
                        { return std::get<4>(job).ToString() == it->first && std::get<1>(job) == it->second; }))
                {
                    ++it;
                    continue;
                }

                const auto [path] = manager.CallMethod<ObjectPath>("GetUnit", it->second);
                const Proxy unit(
                    session.manager->GetConnection(),
                    "org.freedesktop.systemd1",
                    path,
                    InterfaceName("org.freedesktop.systemd1.Unit")
                );

                if (unit.GetProperty<std::string>("ActiveState") != "active")
                {
                    Log().Err("Session startup unit no longer active: " + it->second);
                    StopSession(sessionId);
                    return;
                }

                it = session.startJobs.erase(it);
            }

            FinishSessionStartup(session);
        }
        catch (const DBusException& error)
        {
            if (error.GetCode() != "org.freedesktop.systemd1.NoSuchUnit")
                throw;

            Log().Warn("Session unit disappeared during user manager restart: " + sessionId);
            StopSession(sessionId);
        }
    }

    void SessionManagerService::RefreshSessionState(const std::string& sessionId)
    {
        const auto it = _sessions.find(sessionId);
        if (it == _sessions.end())
            return;

        auto& session = it->second;
        auto& connection = session.manager->GetConnection();

        const Proxy service(
            connection,
            "org.freedesktop.systemd1",
            session.unitPath,
            InterfaceName("org.freedesktop.systemd1.Service"));

        const Proxy unit(
            connection,
            "org.freedesktop.systemd1",
            session.unitPath,
            InterfaceName("org.freedesktop.systemd1.Unit"));

        // Refresh the snapshot, including invalidated properties, instead of
        // replaying old startup signals queued during synchronous method calls.
        // Read only the properties we consume. systemd also exposes complex
        // service properties that this D-Bus wrapper does not deserialize.
        const auto result = service.GetProperty<std::string>("Result");
        const auto mainPid = service.GetProperty<uint32_t>("MainPID");
        const auto state = unit.GetProperty<std::string>("ActiveState");
        session.result = result;

        HandleSessionMainPIDChanged(sessionId, mainPid);
        HandleSessionActiveStateChanged(sessionId, state);
    }

    void SessionManagerService::HandleSessionJobRemoved(const std::string& sessionId, const Message& message)
    {
        const auto [id, path, unit, result]
                = message.GetArgs<uint32_t, ObjectPath, std::string, std::string>();

        const auto it = _sessions.find(sessionId);
        if (it == _sessions.end())
            return;

        auto& session = it->second;
        const auto job = session.startJobs.find(path.ToString());
        if (job == session.startJobs.end() || job->second != unit)
            return;

        session.startJobs.erase(job);

        if (result != "done")
        {
            Log().Err("Session " + sessionId + " failed to start " + unit + ": " + result);
            StopSession(sessionId);
            return;
        }

        FinishSessionStartup(session);
    }

    void SessionManagerService::FinishSessionStartup(SessionInfo& session)
    {
        const auto sessionId = session.id;
        if (session.startJobs.empty())
        {
            if (!session.isGreeter && !session.graphicalSessionStarted)
            {
                try
                {
                    StartGraphicalSession(session);
                }
                catch (const std::exception& e)
                {
                    Log().Err("Failed to start graphical session: " + std::string(e.what()));
                    StopSession(sessionId);
                }
                return;
            }
            session.starting = false;
            RefreshSessionState(sessionId);
        }
    }

    void SessionManagerService::SubscribeToSessionSignals(const std::string& sessionId, const std::string& unitName)
    {
        auto& session = _sessions.at(sessionId);
        auto& connection = session.manager->GetConnection();

        auto message = Message::CreateMethodCall(
            "org.freedesktop.systemd1",
            ObjectPath("/org/freedesktop/systemd1"),
            InterfaceName("org.freedesktop.systemd1.Manager"),
            "GetUnit"
        );

        message.SetArgs(unitName);
        const auto reply = message.SendWithReply(connection);

        session.unitPath = std::get<0>(reply.GetArgs<ObjectPath>());
        session.manager->Watch(connection.SubscribeSignal(
            "org.freedesktop.systemd1",
            session.unitPath,
            InterfaceName("org.freedesktop.DBus.Properties"),
            "PropertiesChanged",
            [this, sessionId](const Message&) { RefreshSessionState(sessionId); }
        ));

        RefreshSessionState(sessionId);
    }

    void SessionManagerService::SpawnUserSessionProcesses(const bool isLoginSession,
                                                          const std::string& username,
                                                          const std::string& sessionId,
                                                          const std::string& seat,
                                                          std::string& outServiceName)
    {
        const auto pwd = getpwnam(username.c_str());
        if (!pwd)
        {
            throw std::runtime_error(std::string("Failed to get user: ") + username);
        }

        std::vector<std::tuple<std::string, DBusVariant>> properties{};
        std::vector<std::tuple<
            std::string,
            std::vector<std::string>,
            bool>> execStart{};

        const std::string sessionServiceName = "session@" + sessionId + ".service";
        outServiceName = sessionServiceName;

        const std::string runtimeDir = "/run/user/" + std::to_string(pwd->pw_uid);
        const std::string envRuntimeDir = "XDG_RUNTIME_DIR=" + runtimeDir;
        const std::string envSessionBusAddr = std::format("DBUS_SESSION_BUS_ADDRESS=unix:path={}/bus", runtimeDir);
        const std::string envSeat = "XDG_SEAT=" + seat;
        const std::string envSessionClass = isLoginSession ? "XDG_SESSION_CLASS=greeter" : "XDG_SESSION_CLASS=user";

        // Spawn the compositor, a.k.a the main process of the session:

        auto msg1 = Message::CreateMethodCall(
            "org.freedesktop.systemd1",
            ObjectPath("/org/freedesktop/systemd1"),
            InterfaceName("org.freedesktop.systemd1.Manager"),
            "StartTransientUnit"
        );

        properties.emplace_back("Description", DBusVariant::make<std::string>("Desktop Session"));
        properties.emplace_back("Slice",       DBusVariant::make<std::string>("session.slice"));

        const std::string dePath = isLoginSession ? JOS_GREETER_BINARY : JOS_DESKTOP_BINARY;
        auto lib = dePath.substr(0, dePath.find_last_of('/')) + "/lib";
        auto bin = dePath.substr(0, dePath.find_last_of('/')) + "/bin";
        properties.emplace_back("Environment", DBusVariant::make<std::vector<std::string>>({
            envRuntimeDir,
            envSessionBusAddr,
            envSeat,
            envSessionClass,
            "XDG_SESSION_ID=" + sessionId,
            "XDG_VTNR=" + std::to_string(_sessions.at(sessionId).vtNumber),
            "XDG_SESSION_TYPE=wayland",
            "XDG_CURRENT_DESKTOP=" + std::string(JOS_DESKTOP_NAME),
            "ZENITH_MULTI_MONITOR_MODE=extend",
            "ZENITH_TRACE_FRAME_TIMING=1",
            "LIBSEAT_BACKEND=logind",
            std::vformat("LD_LIBRARY_PATH=/usr/lib:/lib:{}", std::make_format_args(lib)),
            std::vformat(
                "PATH={}:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",
                std::make_format_args(bin)
            ),
        }));

        execStart.push_back(std::make_tuple(
            dePath,                 // path
            std::vector{dePath},    // args
            false                 // isShell
        ));

        properties.emplace_back("ExecStart", DBusVariant::make(execStart));

        // Only the desktop implements sd_notify. Its start job completes at READY=1.
        properties.emplace_back("Type", DBusVariant::make(std::string(isLoginSession ? "simple" : "notify")));
        if (!isLoginSession)
        {
            properties.emplace_back("NotifyAccess", DBusVariant::make(std::string("main")));
            // Pull in early session services alongside the desktop, without an
            // After= dependency that would delay the desktop's initialization.
            // The desktop retains this passive target even if startup fails
            // before the graphical session target can be started.
            properties.emplace_back("Wants", DBusVariant::make<std::vector<std::string>>({
                "graphical-session-pre.target"
            }));
        }

        msg1.SetArgs(
            outServiceName,            // name
            std::string("replace"),    // mode
            properties,                // properties
            std::vector<std::tuple<std::string, std::vector<std::tuple<std::string, DBusVariant>>>>{} // aux units
        );

        const auto reply1 = msg1.SendWithReply(_sessions.at(sessionId).manager->GetConnection());
        _sessions.at(sessionId).startJobs.emplace(
            std::get<0>(reply1.GetArgs<ObjectPath>()).ToString(),
            sessionServiceName
        );
        properties.clear();
        execStart.clear();

        // Spawn the session daemon, it's like jappeos_core, but on session level:

        auto msg2 = Message::CreateMethodCall(
            "org.freedesktop.systemd1",
            ObjectPath("/org/freedesktop/systemd1"),
            InterfaceName("org.freedesktop.systemd1.Manager"),
            "StartTransientUnit"
        );

        properties.emplace_back("Description", DBusVariant::make<std::string>("Session Daemon"));
        properties.emplace_back("Slice",       DBusVariant::make<std::string>("session.slice"));
        properties.emplace_back("Environment", DBusVariant::make<std::vector<std::string>>({
            envRuntimeDir,
            envSessionBusAddr,
            envSeat,
            envSessionClass,
            "XDG_SESSION_ID=" + sessionId,
            "XDG_VTNR=" + std::to_string(_sessions.at(sessionId).vtNumber),
        }));
        properties.emplace_back("PartOf", DBusVariant::make<std::vector<std::string>>({
            sessionServiceName
        }));
        properties.emplace_back("After", DBusVariant::make<std::vector<std::string>>({
            sessionServiceName
        }));
        properties.emplace_back("Requires", DBusVariant::make<std::vector<std::string>>({
            sessionServiceName
        }));
        properties.emplace_back("Restart",     DBusVariant::make<std::string>("on-failure"));
        properties.emplace_back("RestartUSec", DBusVariant::make<uint64_t>(1500000)); // 1s 500ms

        const std::string sePath = JOS_CORE_SESSION_BINARY;
        execStart.push_back(std::make_tuple(
            sePath,                  // path
            std::vector<std::string>{sePath, "-t", isLoginSession ? "greeter" : "desktop"}, // args
            false                    // isShell
        ));

        properties.emplace_back("ExecStart", DBusVariant::make(execStart));
        properties.emplace_back("Type",      DBusVariant::make(std::string("simple")));

        const std::string sessionDaemonServiceName = "session-daemon@" + sessionId + ".service";
        msg2.SetArgs(
            sessionDaemonServiceName, // name
            std::string("replace"),                     // mode
            properties,                                 // properties
            std::vector<std::tuple<std::string, std::vector<std::tuple<std::string, DBusVariant>>>>{} // aux units
        );

        const auto reply2 = msg2.SendWithReply(_sessions.at(sessionId).manager->GetConnection());
        _sessions.at(sessionId).startJobs.emplace(
            std::get<0>(reply2.GetArgs<ObjectPath>()).ToString(),
            sessionDaemonServiceName
        );
    }

    void SessionManagerService::StartGraphicalSession(SessionInfo& session)
    {
        // Targets cannot be transient. Start the installed template only after
        // desktop readiness; it pulls in graphical-session.target and XDG
        // autostart, which is ordered after the graphical target.
        const std::string targetName = "jappeos-session@" + session.id + ".target";
        auto message = Message::CreateMethodCall(
            "org.freedesktop.systemd1",
            ObjectPath("/org/freedesktop/systemd1"),
            InterfaceName("org.freedesktop.systemd1.Manager"),
            "StartUnit"
        );
        message.SetArgs(targetName, std::string("replace"));

        const auto reply = message.SendWithReply(session.manager->GetConnection());
        session.graphicalSessionStarted = true;
        session.startJobs.emplace(std::get<0>(reply.GetArgs<ObjectPath>()).ToString(), targetName);
    }

    void SessionManagerService::StopGraphicalSession(SessionInfo& session)
    {
        if (!session.graphicalSessionStarted)
            return;

        // Stop only our session's dependency holder. The shared graphical target
        // uses StopWhenUnneeded=yes, so systemd retains it for other sessions
        // (including sessions managed by another desktop) until they also stop.
        auto message = Message::CreateMethodCall(
            "org.freedesktop.systemd1",
            ObjectPath("/org/freedesktop/systemd1"),
            InterfaceName("org.freedesktop.systemd1.Manager"),
            "StopUnit"
        );

        message.SetArgs("jappeos-session@" + session.id + ".target", std::string("replace"));
        message.SendWithReplyIgnore(session.manager->GetConnection());

        session.graphicalSessionStarted = false;
    }

    void SessionManagerService::StartInstallerForSession(const SessionInfo& session) const
    {
        const auto pwd = getpwnam(session.username.c_str());
        if (!pwd)
        {
            throw std::runtime_error(std::string("Failed to get user: ") + session.username);
        }

        std::vector<std::tuple<std::string, DBusVariant>> properties{};
        std::vector<std::tuple<
            std::string,
            std::vector<std::string>,
            bool>> execStart{};

        const std::string runtimeDir = "/run/user/" + std::to_string(pwd->pw_uid);

        properties.emplace_back("Description", DBusVariant::make<std::string>("JappeOS Installer"));
        properties.emplace_back("Slice",       DBusVariant::make<std::string>("session.slice"));
        properties.emplace_back("PartOf",      DBusVariant::make<std::vector<std::string>>({
            session.scopeName
        }));
        properties.emplace_back("After",       DBusVariant::make<std::vector<std::string>>({
            session.scopeName
        }));
        properties.emplace_back("Environment", DBusVariant::make<std::vector<std::string>>({
            "XDG_RUNTIME_DIR=" + runtimeDir,
            std::format("DBUS_SESSION_BUS_ADDRESS=unix:path={}/bus", runtimeDir),
            "XDG_SEAT=" + session.seat,
            "XDG_SESSION_CLASS=user",
            "XDG_SESSION_ID=" + session.id,
            "XDG_VTNR=" + std::to_string(session.vtNumber),
            "XDG_SESSION_TYPE=wayland",
            "XDG_CURRENT_DESKTOP=" + std::string(JOS_DESKTOP_NAME),
            "WAYLAND_DISPLAY=wayland-0",
        }));

        execStart.push_back(std::make_tuple(
            std::string(JOS_INSTALLER_BINARY),
            std::vector<std::string>{JOS_INSTALLER_BINARY},
            false
        ));
        properties.emplace_back("ExecStart", DBusVariant::make(execStart));
        properties.emplace_back("Type",      DBusVariant::make(std::string("simple")));

        auto msg = Message::CreateMethodCall(
            "org.freedesktop.systemd1",
            ObjectPath("/org/freedesktop/systemd1"),
            InterfaceName("org.freedesktop.systemd1.Manager"),
            "StartTransientUnit"
        );

        msg.SetArgs(
            "jappeos-installer@" + session.id + ".service",
            std::string("replace"),
            properties,
            std::vector<std::tuple<std::string, std::vector<std::tuple<std::string, DBusVariant>>>>{}
        );

        msg.SendWithReplyIgnore(session.manager->GetConnection());
        Log().Info(std::format("Started installer for live session `{}`.", session.id));
    }

    void SessionManagerService::ActivateLogindSession(const std::string& sessionId, const std::string& seat) const
    {
        if (sessionId.empty())
            throw std::runtime_error("ActivateLogindSession called with empty sessionId");

        _loginManagerProxy.CallMethodNoReply(
            "ActivateSessionOnSeat",
            sessionId,
            seat
        );

        Log().Debug("Activated logind session: " + sessionId);
    }

    void SessionManagerService::TerminateUserSessionProcesses(const std::string& sessionId)
    {
        const auto it = _sessions.find(sessionId);
        if (it == _sessions.end() || !it->second.manager)
            return;

        const auto& connection = it->second.manager->GetConnection();

        try
        {
            StopGraphicalSession(it->second);
        }
        catch (const std::exception& e)
        {
            Log().Warn("Could not stop graphical session: " + std::string(e.what()));
        }

        // Explicitly stop all units, including a partially completed startup.
        // Keep trying if one unit never existed or has already been collected.
        for (const auto& name : {"jappeos-installer@" + sessionId + ".service",
                                 "session-daemon@" + sessionId + ".service", it->second.scopeName})
        {
            try
            {
                auto message = Message::CreateMethodCall(
                    "org.freedesktop.systemd1",
                    ObjectPath("/org/freedesktop/systemd1"),
                    InterfaceName("org.freedesktop.systemd1.Manager"),
                    "StopUnit"
                );

                message.SetArgs(name, std::string("replace"));
                message.SendWithReplyIgnore(connection);
            }
            catch (const DBusException& e)
            {
                Log().Debug("Could not stop " + name + ": " + e.what());
            }
        }
    }

    void SessionManagerService::TerminatePAMForSession(SessionInfo& session) const
    {
        if (session.leaderPid > 0)
        {
            if (session.controlFd >= 0)
            {
                // Send shutdown signal to child via control pipe
                constexpr char shutdown = '1';
                write(session.controlFd, &shutdown, 1);
            }

            // Wait for child to exit gracefully
            int status;
            pid_t result = waitpid(session.leaderPid, &status, WNOHANG);
            if (result == 0)
            {
                // Give child a moment to clean up
                usleep(500000); // 500ms
                result = waitpid(session.leaderPid, &status, WNOHANG);

                if (result == 0)
                {
                    // Force kill if still running
                    Log().Warn(
                        "Child process did not exit gracefully, forcing termination"
                    );
                    kill(session.leaderPid, SIGKILL);
                    waitpid(session.leaderPid, nullptr, 0);
                }
            }

            if (session.controlFd >= 0)
            {
                close(session.controlFd);
                session.controlFd = -1;
            }

            session.leaderPid = 0;
        }
    }

    void SessionManagerService::HandleSessionMainPIDChanged(const std::string& sessionId, const pid_t newPID)
    {
        const auto it = _sessions.find(sessionId);
        if (it == _sessions.end())
            return;

        auto& vec = it->second.privilegedClientProcesses;
        vec.clear();

        // The user manager is controlled by its user. Never allow its MainPID
        // property to grant privileges to a process owned by another account.
        struct stat status{};
        if (newPID > 0 && stat(("/proc/" + std::to_string(newPID)).c_str(), &status) == 0
            && status.st_uid == it->second.uid)
            vec.push_back(newPID);
    }

    void SessionManagerService::HandleSessionActiveStateChanged(const std::string& sessionId, const std::string& activeState)
    {
        const auto it = _sessions.find(sessionId);
        if (it == _sessions.end())
            return;

        Log().Debug("Active state: " + activeState);
        it->second.activeState = activeState;

        if (!it->second.starting && _isLiveEnvironment
            && activeState == "active"
            && it->second.username == JOS_LIVE_USER_NAME
            && !it->second.installerLaunchScheduled
            && !it->second.installerStarted)
        {
            it->second.installerLaunchScheduled = true;

            struct InstallerLaunchData
            {
                SessionManagerService* self;
                std::string sessionId;
            };

            auto* data = new InstallerLaunchData{this, sessionId};
            it->second.installerSource = g_timeout_add_full(
                G_PRIORITY_DEFAULT,
                5000,
                [](gpointer userData) -> gboolean
                {
                    const auto* data = static_cast<InstallerLaunchData*>(userData);
                    if (!data || !data->self)
                        return G_SOURCE_REMOVE;

                    const auto sessionIt = data->self->_sessions.find(data->sessionId);
                    if (sessionIt == data->self->_sessions.end())
                        return G_SOURCE_REMOVE;

                    auto& session = sessionIt->second;
                    if (session.manager->IsReconnecting())
                        return G_SOURCE_CONTINUE;

                    session.installerSource = 0;
                    if (session.activeState != "active" || session.installerStarted)
                        return G_SOURCE_REMOVE;

                    session.installerStarted = true;
                    try
                    {
                        data->self->StartInstallerForSession(session);
                    }
                    catch (const std::exception& e)
                    {
                        Log().Err(std::format(
                            "Failed to start installer for session `{}`: {}",
                            data->sessionId,
                            e.what()
                        ));
                    }

                    return G_SOURCE_REMOVE;
                },
                data,
                [](gpointer value) { delete static_cast<InstallerLaunchData*>(value); }
            );
        }

        EvaluateSessionState(it->second);
    }

    void SessionManagerService::EvaluateSessionState(const SessionInfo& session)
    {
        if (session.starting)
            return;

        if (session.activeState == "failed" || (session.result != "success" && !session.result.empty()))
        {
            Log().Warn(std::format(
                "Session `{}` will be stopped: ActiveState={}, Result={}",
                session.id, session.activeState, session.result
            ));
            StopSession(session.id);
            return;
        }

        if (session.activeState == "inactive" && session.result == "success")
        {
            Log().Debug(std::format(
                "Session `{}` will be stopped because activeState==inactive && result==success",
                session.id
            ));
            StopSession(session.id);
        }
    }

    bool SessionManagerService::IsGreeter(const uid_t callerUid) const
    {
        const auto it = _sessions.find(_greeterSessionID);
        if (it == _sessions.end())
            return false;

        if (callerUid == it->second.uid) return true;
        return false;
    }

    std::string SessionManagerService::QueryLogindSessionForPid(const pid_t pid, ObjectPath& outObjectPath) const noexcept
    {
        try
        {
            // The PAM helper is the actual logind session leader, unlike apps
            // subsequently launched under user@UID.service.
            const auto reply = _loginManagerProxy.CallMethod<ObjectPath>(
                "GetSessionByPID",
                static_cast<uint32_t>(pid)
            );

            outObjectPath = std::get<0>(reply);

            const Proxy session(
                *_conn,
                "org.freedesktop.login1",
                outObjectPath,
                InterfaceName("org.freedesktop.login1.Session")
            );

            return session.GetProperty<std::string>("Id");
        }
        catch (const std::exception& e)
        {
            Log().Err("QueryLogindSessionForPid error: " + std::string(e.what()));
            return "";
        }
    }

    std::string SessionManagerService::QueryLogindSeatForSession(const std::string& sessionId,
                                                                    const ObjectPath& sessionObjectPath) const noexcept
    {
        try
        {
            if (sessionObjectPath == ObjectPath())
                throw std::runtime_error("Invalid object path");

            auto msg = Message::CreateMethodCall(
                "org.freedesktop.login1",
                sessionObjectPath,
                InterfaceName("org.freedesktop.DBus.Properties"),
                "Get"
            );

            msg.SetArgs(std::string("org.freedesktop.login1.Session"), std::string("Seat"));
            const auto reply = msg.SendWithReply(*_conn);
            const auto [seatv] = reply.GetArgs<DBusVariant>();

            // Newer systemd (>= 251) returns (string, object_path)
            const auto [seatId, seatPath] = seatv.get<std::tuple<std::string, ObjectPath>>();

            if (seatPath == ObjectPath())
                throw std::runtime_error("Invalid object path");

            const auto seat = std::string(seatPath.Leaf());
            Log().Debug("Session " + sessionId + " is on seat " + seat);
            return seat;
        }
        catch (const std::exception& e)
        {
            Log().Warn("QueryLogindSeatForSession defaulting to seat0, because of error: " + std::string(e.what()));
            return "seat0";
        }
    }

    std::string SessionManagerService::GenerateFallbackSessionId()
    {
        static std::atomic<uint64_t> counter{0};

        const auto now = std::chrono::system_clock::now().time_since_epoch();
        const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();

        const uint64_t id = counter.fetch_add(1, std::memory_order_relaxed);

        std::string sessionId = "local-" + std::to_string(millis) + "-" + std::to_string(id);
        Log().Debug("Generated fallback session ID: " + sessionId);
        return sessionId;
    }

    int SessionManagerService::FindFreeTTY()
    {
        const int fd = open("/dev/tty0", O_RDONLY | O_CLOEXEC);
        if (fd < 0)
            return -1;

        int next = -1;
        if (ioctl(fd, VT_OPENQRY, &next) < 0)
            next = -1;

        close(fd);
        return next;
    }

    int SessionManagerService::ActivateTTY(const int vt)
    {
        if (vt <= 0)
            return -1;

        char path[32];
        snprintf(path, sizeof(path), "/dev/tty%d", vt);

        const int fd = open(path, O_RDWR | O_CLOEXEC | O_NOCTTY);
        if (fd < 0)
        {
            fprintf(stderr, "Failed to open %s: %s\n", path, strerror(errno));
            return -1;
        }

        if (ioctl(fd, VT_ACTIVATE, vt) < 0)
        {
            fprintf(stderr, "VT_ACTIVATE failed for %s: %s\n", path, strerror(errno));
            close(fd);
            return -1;
        }

        if (ioctl(fd, VT_WAITACTIVE, vt) < 0)
        {
            fprintf(stderr, "VT_WAITACTIVE failed for %s: %s\n", path, strerror(errno));
            close(fd);
            return -1;
        }

        return fd; // keep open; caller owns fd
    }

    std::optional<pid_t> SessionManagerService::GetParentPid(pid_t pid)
    {
        std::ifstream statFile("/proc/" + std::to_string(pid) + "/stat");
        if (!statFile.is_open())
            return std::nullopt;

        std::string comm;
        char state;
        pid_t ppid;

        // Format: pid (comm) state ppid ...
        statFile >> pid >> comm >> state >> ppid;

        if (statFile.fail())
            return std::nullopt;

        return ppid;
    }

    int SessionManagerService::PAMConversation(const int num_msg,
                                                  const pam_message** msg,
                                                  pam_response** resp,
                                                  void* appdata_ptr)
    {
        const auto* ctx = static_cast<PamConversationCtx*>(appdata_ptr);
        if (num_msg <= 0) return PAM_CONV_ERR;
        pam_response* r = static_cast<struct pam_response*>(calloc(num_msg, sizeof(*r)));
        for (int i = 0; i < num_msg; ++i)
        {
            if (msg[i]->msg_style == PAM_PROMPT_ECHO_OFF)
            {
                if (!r) return PAM_BUF_ERR;
                char* dup = strdup(ctx->password.c_str());
                if (!dup)
                {
                    free(r);
                    return PAM_BUF_ERR;
                }
                r[i].resp = dup;
                r[i].resp_retcode = 0;
            }
            else
            {
                // TODO: Handle other message styles as needed
                r[i].resp = nullptr;
            }
        }
        *resp = r;
        return PAM_SUCCESS;
    }

}
