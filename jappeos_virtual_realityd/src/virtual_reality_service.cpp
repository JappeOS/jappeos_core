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

#include "virtual_reality_service.h"

namespace JappeStudios::JappeOS::VirtualRealityd
{

    VirtualRealityService::VirtualRealityService() :
        _conn(DaemonCore::Daemon::GetConnection()),
        _object(_conn, DaemonCore::Daemon::GetBaseObject()),
        _iface(_object.CreateInterface(DaemonCore::Daemon::GetBaseInterface())),
        _backendAvailable     (_conn, _iface, "BackendAvailable",      false),
        _backendRunning       (_conn, _iface, "BackendRunning",        false),
        _headsetConnected     (_conn, _iface, "HeadsetConnected",      false),
        _sessionRunning       (_conn, _iface, "SessionRunning",        false),
        _pairingEnabled       (_conn, _iface, "PairingEnabled",        false),
        _headsetName          (_conn, _iface, "HeadsetName",           std::string()),
        _pairedDevices        (_conn, _iface, "PairedDevices",         {}),
        _supportedRefreshRates(_conn, _iface, "SupportedRefreshRates", {}),
        _handTrackingSupported(_conn, _iface, "HandTrackingSupported", false),
        _eyeTrackingSupported (_conn, _iface, "EyeTrackingSupported",  false),
        _faceTrackingSupported(_conn, _iface, "FaceTrackingSupported", false)
    {
        // Prop would include the PIN in every change broadcast.
        _iface.RegisterProperty<std::string>("PairingPin", [this]
        {
            return _backend ? _backend->GetPairingPin() : std::string();
        });

        _iface.RegisterMethod("SetState",         [&](const auto& m) { OnSetState(m); });
        _iface.RegisterMethod("EnablePairing",    [&](const auto& m) { OnEnablePairing(m); });
        _iface.RegisterMethod("DisablePairing",   [&](const auto& m) { OnDisablePairing(m); });
        _iface.RegisterMethod("DisconnectDevice", [&](const auto& m) { OnDisconnectDevice(m); });
        _iface.RegisterMethod("ForgetDevice",     [&](const auto& m) { OnForgetDevice(m); });
        _iface.RegisterMethod("RenameDevice",     [&](const auto& m) { OnRenameDevice(m); });
    }

    VirtualRealityService::~VirtualRealityService()
    {
        try
        {
            SetState(false);
        }
        catch (const std::exception& e)
        {
            Log().Err("Failed to stop backend upon cleanup: " + std::string(e.what()));
        }
        catch (...)
        {
            Log().Err("Failed to stop backend upon cleanup: unknown error.");
        }
    }

    void VirtualRealityService::SetState(const bool enabled)
    {
        if ((enabled && _backend && _backend->IsBackendAvailable()) || (!enabled && _backend == nullptr))
            return;

        if (enabled)
        {
            _backend.reset();
            Log().Info("Starting backend.");
            try
            {
                _backend = std::make_unique<Backends::WiVRnBackend>(_conn);

                _backend->OnIsBackendAvailableChanged.Subscribe(
                    [&](const bool& v) { HandleBackendAvailable(v); HandleBackendRunning(v); }
                );
                _backend->OnIsHeadsetConnectedChanged.Subscribe(
                    [&](const bool& v) { HandleBackendHeadsetConnected(v); }
                );
                _backend->OnIsSessionRunningChanged.Subscribe(
                    [&](const bool& v) { HandleBackendSessionRunning(v); }
                );
                _backend->OnIsPairingEnabledChanged.Subscribe(
                    [&](const bool& v) { HandleBackendPairingEnabled(v); }
                );
                _backend->OnPairingPinChanged.Subscribe(
                    [&](const std::string&) { InvalidatePairingPin(); }
                );
                _backend->OnHeadsetNameChanged.Subscribe(
                    [&](const std::string& v) { HandleHeadsetName(v); }
                );
                _backend->OnPairedDevicesChanged.Subscribe(
                    [&](const PairedDevicesList& v) { HandlePairedDevices(v); }
                );
                _backend->OnSupportedRefreshRatesChanged.Subscribe(
                    [&](const std::vector<double>& v) { HandleSupportedRefreshRates(v); }
                );
                _backend->OnHandTrackingSupportedChanged.Subscribe(
                    [&](const bool& v) { HandleHandTrackingSupported(v); }
                );
                _backend->OnEyeTrackingSupportedChanged.Subscribe(
                    [&](const bool& v) { HandleEyeTrackingSupported(v); }
                );
                _backend->OnFaceTrackingSupportedChanged.Subscribe(
                    [&](const bool& v) { HandleFaceTrackingSupported(v); }
                );

                HandleBackendAvailable(_backend->IsBackendAvailable());
                HandleBackendRunning(true);
                HandleBackendHeadsetConnected(_backend->IsHeadsetConnected());
                HandleBackendSessionRunning(_backend->IsSessionRunning());
                HandleBackendPairingEnabled(_backend->IsPairingEnabled());
                if (!_backend->GetPairingPin().empty())
                    InvalidatePairingPin();
                HandleHeadsetName(_backend->GetHeadsetName());
                HandlePairedDevices(_backend->GetPairedDevices());
                HandleSupportedRefreshRates(_backend->GetSupportedRefreshRates());
                HandleHandTrackingSupported(_backend->IsHandTrackingSupported());
                HandleEyeTrackingSupported(_backend->IsEyeTrackingSupported());
                HandleFaceTrackingSupported(_backend->IsFaceTrackingSupported());

                _backend->OnBackendError.Subscribe(
                    [&](const std::string& v) { HandleBackendError(v); }
                );
            }
            catch (const std::exception& e)
            {
                _backend = nullptr;
                Log().Err("Failed to start backend: " + std::string(e.what()));
                throw;
            }
            return;
        }

        Log().Info("Stopping backend.");
        const bool hadPairingPin = !_backend->GetPairingPin().empty();
        _backend = nullptr;
        if (hadPairingPin)
            InvalidatePairingPin();
        HandleBackendAvailable(false);
        HandleBackendRunning(false);
        HandleBackendHeadsetConnected(false);
        HandleBackendSessionRunning(false);
        HandleBackendPairingEnabled(false);
        HandleHeadsetName(std::string());
        HandlePairedDevices({});
        HandleSupportedRefreshRates({});
        HandleHandTrackingSupported(false);
        HandleEyeTrackingSupported(false);
        HandleFaceTrackingSupported(false);
    }

    void VirtualRealityService::OnSetState(const Message& message)
    {
        const auto [state] = message.GetArgs<bool>();
        SetState(state);
        Message::CreateMethodReturn(message).Send(_conn);
    }

    Backends::WiVRnBackend& VirtualRealityService::RequireBackend() const
    {
        if (!_backend || !_backend->IsBackendAvailable())
            throw DBusException(DBUS_ERROR_FAILED, "WiVRn is unavailable");
        return *_backend;
    }

    void VirtualRealityService::OnEnablePairing(const Message& message) const
    {
        const auto [timeout] = message.GetArgs<int32_t>();
        const auto pin = RequireBackend().EnablePairing(timeout);
        auto reply = Message::CreateMethodReturn(message);
        reply.SetArgs(pin);
        reply.Send(_conn);
    }

    void VirtualRealityService::OnDisablePairing(const Message& message) const
    {
        RequireBackend().DisablePairing();
        Message::CreateMethodReturn(message).Send(_conn);
    }

    void VirtualRealityService::OnDisconnectDevice(const Message& message) const
    {
        RequireBackend().Disconnect();
        Message::CreateMethodReturn(message).Send(_conn);
    }

    void VirtualRealityService::OnForgetDevice(const Message& message) const
    {
        const auto [deviceId] = message.GetArgs<std::string>();
        RequireBackend().RevokeKey(deviceId);
        Message::CreateMethodReturn(message).Send(_conn);
    }

    void VirtualRealityService::OnRenameDevice(const Message& message) const
    {
        const auto [deviceId, name] = message.GetArgs<std::string, std::string>();
        RequireBackend().RenameKey(deviceId, name);
        Message::CreateMethodReturn(message).Send(_conn);
    }

    void VirtualRealityService::InvalidatePairingPin() const
    {
        auto signal = Message::CreateSignal(
            _object.GetPath(),
            InterfaceName("org.freedesktop.DBus.Properties"),
            "PropertiesChanged"
        );
        signal.SetArgs(
            _iface.GetName().ToString(),
            std::map<std::string, DBusVariant>{},
            std::vector<std::string>{"PairingPin"}
        );
        signal.Send(_conn);
    }

    void VirtualRealityService::EmitBackendError(const std::string& errorMessage) const
    {
        auto signal = Message::CreateSignal(
            _object.GetPath(),
            _iface.GetName(),
            "BackendError"
        );
        signal.SetArgs(errorMessage);
        signal.Send(_conn);
    }

    void VirtualRealityService::HandleBackendAvailable(const bool available)
    {
        _backendAvailable.Set(_backend != nullptr ? available : false);
    }

    void VirtualRealityService::HandleBackendRunning(const bool running)
    {
        _backendRunning.Set(running);
    }

    void VirtualRealityService::HandleBackendHeadsetConnected(const bool connected)
    {
        _headsetConnected.Set(connected);
    }

    void VirtualRealityService::HandleBackendSessionRunning(const bool running)
    {
        _sessionRunning.Set(running);
    }

    void VirtualRealityService::HandleBackendPairingEnabled(const bool enabled)
    {
        _pairingEnabled.Set(enabled);
    }

    void VirtualRealityService::HandleHeadsetName(const std::string& name)
    {
        _headsetName.Set(std::string(name));
    }

    void VirtualRealityService::HandlePairedDevices(const PairedDevicesList& devices)
    {
        _pairedDevices.Set(PairedDevicesList{devices});
    }

    void VirtualRealityService::HandleSupportedRefreshRates(const std::vector<double>& refreshRates)
    {
        _supportedRefreshRates.Set(std::vector{refreshRates});
    }

    void VirtualRealityService::HandleHandTrackingSupported(const bool supported)
    {
        _handTrackingSupported.Set(supported);
    }

    void VirtualRealityService::HandleEyeTrackingSupported(const bool supported)
    {
        _eyeTrackingSupported.Set(supported);
    }

    void VirtualRealityService::HandleFaceTrackingSupported(const bool supported)
    {
        _faceTrackingSupported.Set(supported);
    }

    void VirtualRealityService::HandleBackendError(const std::string& errorMessage) const
    {
        EmitBackendError(errorMessage);
    }

}