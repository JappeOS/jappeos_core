/*
 * jappeos_virtual_realityd, Virtual reality daemon for JappeOS.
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

#include "dbus/dbus_wrapper.h"
#include "utils/event.h"
#include "../process/managed_process.h"

using namespace JappeStudios::JappeOS::DaemonCore::DBus;
using namespace JappeStudios::JappeOS::DaemonCore::Utils;
using namespace JappeStudios::JappeOS::VirtualRealityd::Process;

namespace JappeStudios::JappeOS::VirtualRealityd::Backends
{
    using PairedDevicesList = std::vector<std::tuple<std::string, std::string, int64_t>>;

    /**
     * @brief The WiVRn VR backend. Construct first, get initial values, then listen for events until cleanup.
     */
    class WiVRnBackend
    {
    public:
        Event<bool> OnIsBackendAvailableChanged {"OnIsBackendAvailableChanged"};
        Event<bool> OnIsHeadsetConnectedChanged {"OnIsHeadsetConnectedChanged"};
        Event<bool> OnIsSessionRunningChanged {"OnIsSessionRunningChanged"};
        Event<bool> OnIsPairingEnabledChanged {"OnIsPairingEnabledChanged"};
        Event<std::string> OnPairingPinChanged {"OnPairingPinChanged"};
        Event<std::string> OnHeadsetNameChanged {"OnHeadsetNameChanged"};
        Event<std::string> OnConfigurationChanged {"OnConfigurationChanged"};
        Event<PairedDevicesList> OnPairedDevicesChanged {"OnPairedDevicesChanged"};
        Event<std::vector<double>> OnSupportedRefreshRatesChanged {"OnSupportedRefreshRatesChanged"};
        Event<bool> OnHandTrackingSupportedChanged {"OnHandTrackingSupportedChanged"};
        Event<bool> OnEyeTrackingSupportedChanged {"OnEyeTrackingSupportedChanged"};
        Event<bool> OnFaceTrackingSupportedChanged {"OnFaceTrackingSupportedChanged"};

        Event<std::string> OnBackendError {"OnBackendError"};

        explicit WiVRnBackend(Connection& conn);
        ~WiVRnBackend();

        [[nodiscard]] bool IsBackendAvailable() const;
        [[nodiscard]] bool IsHeadsetConnected() const;
        [[nodiscard]] bool IsSessionRunning() const;
        [[nodiscard]] bool IsPairingEnabled() const;
        [[nodiscard]] std::string GetPairingPin() const;
        [[nodiscard]] std::string GetHeadsetName() const;
        [[nodiscard]] std::string GetConfiguration() const;
        [[nodiscard]] PairedDevicesList GetPairedDevices() const;
        [[nodiscard]] std::vector<double> GetSupportedRefreshRates() const;
        [[nodiscard]] bool IsHandTrackingSupported() const;
        [[nodiscard]] bool IsEyeTrackingSupported() const;
        [[nodiscard]] bool IsFaceTrackingSupported() const;

        void SetConfiguration(const std::string& json) const;

        [[nodiscard]] std::string EnablePairing(int32_t timeoutSecs) const;
        void DisablePairing() const;

        void Disconnect() const;

        void RevokeKey(const std::string& publicKey) const;

        void RenameKey(const std::string& publicKey,
                       const std::string& name) const;

    public:
        static std::string GetBackendName();

    private:
        ManagedProcess _server;
        Proxy _proxy;

        SignalSubscription _subOwnerChanged;
        SignalSubscription _subHeadsetConnectionChanged;
        SignalSubscription _subSessionRunningChanged;
        SignalSubscription _subPairingEnabledChanged;
        SignalSubscription _subPairingPinChanged;
        SignalSubscription _subHeadsetNameChanged;
        SignalSubscription _subConfigurationChanged;
        SignalSubscription _subPairedDevicesChanged;
        SignalSubscription _subSupportedRefreshRatesChanged;
        SignalSubscription _subHandTrackingSupportedChanged;
        SignalSubscription _subEyeTrackingSupportedChanged;
        SignalSubscription _subFaceTrackingSupportedChanged;

        SignalSubscription _subBackendError;

        bool _isBackendAvailable = false;
        bool _isHeadsetConnected = false;
        bool _isSessionRunning = false;
        bool _isPairingEnabled = false;
        std::string _pairingPin;
        std::string _headsetName;
        std::string _configuration;
        PairedDevicesList _pairedDevices;
        std::vector<double> _supportedRefreshRates;
        bool _isHandTrackingSupported = false;
        bool _isEyeTrackingSupported = false;
        bool _isFaceTrackingSupported = false;

        std::string StartBackend(Connection& conn);

        void HandleBackendStarted();
        void HandleBackendStopped();
        void HandleHeadsetConnected(bool connected);
        void HandleSessionRunning(bool sessionRunning);
        void HandlePairingEnabled(bool enabled);
        void RefreshPairingPin();
        void HandlePairingPinChanged(std::string pin);
        void HandleHeadsetNameChanged(std::string name);
        void HandleConfigurationChanged(std::string config);
        void HandlePairedDevicesChanged(PairedDevicesList devices);
        void HandleSupportedRefreshRatesChanged(std::vector<double> refreshRates);
        void HandleHandTrackingSupported(bool supported);
        void HandleEyeTrackingSupported(bool supported);
        void HandleFaceTrackingSupported(bool supported);

        void HandleBackendError(const Message& message) const;

    private:
        CREATE_LOGGER("WiVRnBackend")
    };
}
