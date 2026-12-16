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

#include <security/pam_appl.h>

#include "../service.h"
#include "../../logger.h"
#include "user_manager_watch.h"
#include "../../event.h"

namespace JappeStudios::JappeOS::JappeOSCore::Services::SessionManager
{
    // TODO(Jun 30 26): Test wrong-password cases again.

    struct PamConversationCtx
    {
        std::string password;
    };

    struct SessionInfo
    {
        std::string        id;
        std::string        username;
        std::string        scopeName;
        uid_t              uid;
        pid_t              leaderPid;
        int                controlFd;
        std::string        seat;
        int                vtNumber = 0;
        std::vector<pid_t> privilegedClientProcesses;
        std::string        activeState;
        std::string        result;
        bool               installerLaunchScheduled = false;
        bool               installerStarted = false;
        guint              installerSource = 0;
        std::shared_ptr<UserManagerWatch> manager;
        ObjectPath         unitPath;
        bool               isGreeter = false;
        bool               isLocked = false;
        bool               isConfirmedLocked = false;
        guint              confirmLockedTask = 0;
        uint32_t           confirmLockedTransactionId = 0;
        bool               graphicalSessionStarted = false;
        bool               starting = true;
        std::map<std::string, std::string> startJobs; // job path -> unit name
    };

    class SessionManagerService : public Service
    {
    public:
        explicit SessionManagerService(ServiceManager* serviceManager, Connection* conn);
        ~SessionManagerService() override;
        [[nodiscard]] std::string GetName() const override { return "SessionManagerService"; }

        bool IsManagedUserSession(uid_t uid) const;
        [[nodiscard]] bool IsPrivilegedClientProcess(pid_t pid, bool allowChildProcesses = false) const;

    public:
        static constexpr auto JOS_CORE_SESSION_BINARY      = "/usr/lib/jappeos_core/jappeos_session";
        static constexpr auto JOS_INSTALLER_BINARY         = "/opt/jappeos_installer/jappeos_installer";
        static constexpr auto JOS_DESKTOP_BINARY           = "/usr/bin/jappeos_desktop";
        static constexpr auto JOS_GREETER_BINARY           = "/usr/bin/jappeos_greeter";
        static constexpr auto PAM_SERVICE_GREETER          = "jappeos-greeter";
        static constexpr auto PAM_SERVICE_LOGIN            = "jappeos-login";
        static constexpr auto PAM_SERVICE_LOGIN_NOPASSWORD = "jappeos-login-nopassword";
        static constexpr auto PAM_SERVICE_UNLOCK           = "jappeos-unlock";
        static constexpr auto JOS_DESKTOP_NAME             = "JappeOS Desktop";
        static constexpr auto JOS_GREETER_USER             = "jos-greeter";

    private:
        Object _object;
        Interface& _iface;
        Proxy _loginManagerProxy;
        std::map<std::string, pam_handle_t*> _activePAMHandles;
        std::map<std::string, SessionInfo>   _sessions;
        std::unique_ptr<SignalSubscription> _subPrepareForSleep;
        std::optional<size_t> _subSleepAllSessionsConfirmedLocked = std::nullopt;
        UnixFd      _suspendInhibitFd;
        Event<>     _onAllSessionsConfirmedLocked{ "OnAllSessionsConfirmedLocked" };
        std::string _greeterSessionID;
        bool        _isGreeterActive = false;
        bool        _isLiveEnvironment;
        bool        _autologinAttempted = false;
        bool        _goingToSleep = false;

        // D-Bus interface

        void SharedPolicy(const Message& message) const;

        void OnCreateSession(const Message& message);
        void OnStopSession(const Message& message);
        void OnListSessions(const Message& message) const;
        void OnGetSessionID(const Message& message) const;
        void OnLockSession(const Message& message);
        void OnUnlockSession(const Message& message);
        void OnConfirmSessionLocked(const Message& message);
        void OnIsSessionLocked(const Message& message);
        void EmitSessionLocked(const std::string& sessionId, uint32_t lockRequestId) const;
        void EmitSessionUnlocked(const std::string& sessionId) const;
        void HandlePrepareForSleep(const Message& message);

        // Internal methods

        void PrepareForSleep(bool goingToSleep);

        void CreateLoginSession();
        void StopLoginSession();
        void CreateSession(const std::string& username,
                           const std::string& password,
                           std::string& outSessionId,
                           uid_t& outUid,
                           std::string& outSeat,
                           bool isLoginSession = false,
                           const char* pamServiceOverride = nullptr);
        void StopSession(std::string sessionId);
        bool TryAutologinSession();
        void LockSession(SessionInfo& session);
        void UnlockSession(SessionInfo& session, const std::string& password);
        void SetSessionConfirmedLocked(SessionInfo& session);
        bool AllSessionsConfirmedLocked();

        void AuthenticateAndOpenPAMSession(const std::string& service,
                                           const std::string& username,
                                           const std::string& password,
                                           int& outControlFd,
                                           pid_t& outChildPid,
                                           int& outVTNumber);
        int AuthenticatePAM(pam_handle_t* pamh);
        bool AuthenticateUser(const std::string& service,
                              const std::string& username,
                              const std::string& password);
        void ConnectUserManager(const std::string& sessionId);
        void WatchManagerJobs(const std::string& sessionId);
        void RestoreUserManager(const std::string& sessionId);
        void FinishSessionStartup(SessionInfo& session);
        void RefreshSessionState(const std::string& sessionId);
        void HandleSessionJobRemoved(const std::string& sessionId, const Message& message);
        void SubscribeToSessionSignals(const std::string& sessionId, const std::string& unitName);
        void SpawnUserSessionProcesses(bool isLoginSession,
                                       const std::string& username,
                                       const std::string& sessionId,
                                       const std::string& seat,
                                       std::string& outServiceName);
        void StartGraphicalSession(SessionInfo& session);
        void StopGraphicalSession(SessionInfo& session);
        void StartInstallerForSession(const SessionInfo& session) const; // <-- TODO: In the future, start from installer service, by listening to session service
        void ActivateLogindSession(const std::string& sessionId, const std::string& seat) const;
        void TerminateUserSessionProcesses(const std::string& sessionId);
        void TerminatePAMForSession(SessionInfo& session) const;

        void HandleSessionMainPIDChanged(const std::string& sessionId, pid_t newPID);
        void HandleSessionActiveStateChanged(const std::string& sessionId, const std::string& activeState);
        void EvaluateSessionState(const SessionInfo& session);

        [[nodiscard]] bool IsGreeter(uid_t callerUid) const;
        [[nodiscard]] std::string QueryLogindSessionForPid(pid_t pid, ObjectPath& outObjectPath) const noexcept;
        [[nodiscard]] std::string QueryLogindSeatForSession(const std::string& sessionId,
                                                            const ObjectPath& sessionObjectPath) const noexcept;

    private:
        static JappeOSCore::Logger& Log()
        {
            static JappeOSCore::Logger instance{"SessionManagerService"};
            return instance;
        }

        [[nodiscard]] static std::string GenerateFallbackSessionId();
        static int FindFreeTTY();
        static int ActivateTTY(int vt);
        [[nodiscard]] static std::optional<pid_t> GetParentPid(pid_t pid);

        static int PAMConversation(int num_msg,
                                   const pam_message** msg,
                                   pam_response** resp,
                                   void* appdata_ptr);
    };
}
