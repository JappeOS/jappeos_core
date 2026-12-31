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

#include "daemon.h"
#include "backends/wivrn_backend.h"

using namespace JappeStudios::JappeOS::DaemonCore::DBus;

namespace JappeStudios::JappeOS::VirtualRealityd
{
    using PairedDevicesList = std::vector<std::tuple<std::string, std::string, int64_t>>;

    class VirtualRealityService : public DaemonCore::DaemonClass
    {
    public:
        explicit VirtualRealityService();
        ~VirtualRealityService() override;

        void SetState(bool enabled);

    private:
        Connection& _conn;
        Object      _object;
        Interface&  _iface;

        std::unique_ptr<Backends::WiVRnBackend> _backend = nullptr;

        Prop<bool> _backendAvailable;
        Prop<bool> _backendRunning;
        Prop<bool> _headsetConnected;
        Prop<bool> _sessionRunning;
        Prop<bool> _pairingEnabled;
        Prop<std::string> _headsetName;
        Prop<PairedDevicesList> _pairedDevices;
        Prop<std::vector<double>> _supportedRefreshRates;
        Prop<bool> _handTrackingSupported;
        Prop<bool> _eyeTrackingSupported;
        Prop<bool> _faceTrackingSupported;
        //Prop<std::string> _jsonConfig;

        Backends::WiVRnBackend& RequireBackend() const;
        void OnSetState(const Message& message);
        void OnEnablePairing(const Message& message) const;
        void OnDisablePairing(const Message& message) const;
        void OnDisconnectDevice(const Message& message) const;
        void OnForgetDevice(const Message& message) const;
        void OnRenameDevice(const Message& message) const;

        void InvalidatePairingPin() const;
        void EmitBackendError(const std::string& errorMessage) const;

        void HandleBackendAvailable(bool available);
        void HandleBackendRunning(bool running);
        void HandleBackendHeadsetConnected(bool connected);
        void HandleBackendSessionRunning(bool running);
        void HandleBackendPairingEnabled(bool enabled);
        void HandleHeadsetName(const std::string& name);
        void HandlePairedDevices(const PairedDevicesList& devices);
        void HandleSupportedRefreshRates(const std::vector<double>& refreshRates);
        void HandleHandTrackingSupported(bool supported);
        void HandleEyeTrackingSupported(bool supported);
        void HandleFaceTrackingSupported(bool supported);

        void HandleBackendError(const std::string& errorMessage) const;

    private:
        CREATE_LOGGER("VirtualRealityService")
    };
}