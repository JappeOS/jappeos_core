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

#include "wivrn_backend.h"

namespace JappeStudios::JappeOS::VirtualRealityd::Backends
{

    WiVRnBackend::WiVRnBackend(Connection& conn) :
        _proxy(
            conn,
            StartBackend(conn),
            ObjectPath("/io/github/wivrn/Server"),
            InterfaceName("io.github.wivrn.Server")
        ),
        _subOwnerChanged(
            _proxy.SubscribeOwnerChanged(
                [this](const std::string&, const std::string& newOwner)
                {
                    if (newOwner.empty())
                        HandleBackendStopped();
                }
            )
        ),
        _subHeadsetConnectionChanged(
            _proxy.SubscribePropertyChanged<bool>(
                "HeadsetConnected",
                [this](const bool& connected) { HandleHeadsetConnected(connected); }
            )
        ),
        _subSessionRunningChanged(
            _proxy.SubscribePropertyChanged<bool>(
                "SessionRunning",
                [this](const bool& running) { HandleSessionRunning(running); }
            )
        ),
        _subPairingEnabledChanged(
            _proxy.SubscribePropertyChanged<bool>(
                "PairingEnabled",
                [this](const bool& enabled) { HandlePairingEnabled(enabled); }
            )
        ),
        _subPairingPinChanged(
            _proxy.SubscribePropertyChanged<std::string>(
                "Pin",
                [this](const std::string& pin) { HandlePairingPinChanged(pin); },
                [this] { RefreshPairingPin(); }
            )
        ),
        _subHeadsetNameChanged(
            _proxy.SubscribePropertyChanged<std::string>(
                "SystemName",
                [this](const std::string& name) { HandleHeadsetNameChanged(name); }
            )
        ),
        _subConfigurationChanged(
            _proxy.SubscribePropertyChanged<std::string>(
                "JsonConfiguration",
                [this](const std::string& conf) { HandleConfigurationChanged(conf); }
            )
        ),
        _subPairedDevicesChanged(
            _proxy.SubscribePropertyChanged<PairedDevicesList>(
                "KnownKeys",
                [this](const PairedDevicesList& devices) { HandlePairedDevicesChanged(devices); }
            )
        ),
        _subSupportedRefreshRatesChanged(
            _proxy.SubscribePropertyChanged<std::vector<double>>(
                "AvailableRefreshRates",
                [this](const std::vector<double>& refreshRates) { HandleSupportedRefreshRatesChanged(refreshRates); }
            )
        ),
        _subHandTrackingSupportedChanged(
            _proxy.SubscribePropertyChanged<bool>(
                "HandTracking",
                [this](const bool& supported) { HandleHandTrackingSupported(supported); }
            )
        ),
        _subEyeTrackingSupportedChanged(
            _proxy.SubscribePropertyChanged<bool>(
                "EyeGaze",
                [this](const bool& supported) { HandleEyeTrackingSupported(supported); }
            )
        ),
        _subFaceTrackingSupportedChanged(
            _proxy.SubscribePropertyChanged<bool>(
                "FaceTracking",
                [this](const bool& supported) { HandleFaceTrackingSupported(supported); }
            )
        ),
        _subBackendError(
            _proxy.SubscribeSignal(
                "ServerError",
                [this](const Message& m) { HandleBackendError(m); }
            )
        )
    {
        HandleHeadsetConnected(_proxy.GetProperty<bool>("HeadsetConnected"));
        HandleSessionRunning(_proxy.GetProperty<bool>("SessionRunning"));
        HandlePairingEnabled(_proxy.GetProperty<bool>("PairingEnabled"));
        HandleHeadsetNameChanged(_proxy.GetProperty<std::string>("SystemName"));
        HandleConfigurationChanged(_proxy.GetProperty<std::string>("JsonConfiguration"));
        HandlePairedDevicesChanged(_proxy.GetProperty<PairedDevicesList>("KnownKeys"));
        HandleSupportedRefreshRatesChanged(_proxy.GetProperty<std::vector<double>>("AvailableRefreshRates"));
        HandleHandTrackingSupported(_proxy.GetProperty<bool>("HandTracking"));
        HandleEyeTrackingSupported(_proxy.GetProperty<bool>("EyeGaze"));
        HandleFaceTrackingSupported(_proxy.GetProperty<bool>("FaceTracking"));

        HandleBackendStarted();
    }

    WiVRnBackend::~WiVRnBackend()
    {
        if (!_server.IsRunning())
            return;

        try
        {
            _proxy.CallMethodNoReply("Quit");
            if (!_server.WaitFor(std::chrono::seconds(2)))
                _server.Stop(std::chrono::seconds(3));
        }
        catch (const std::exception& error)
        {
            // ManagedProcess still owns cleanup if the bus has disappeared.
            Log().Err("WiVRn shutdown failed: " + std::string(error.what()));
        }
    }

    bool WiVRnBackend::IsBackendAvailable() const { return _isBackendAvailable; }
    bool WiVRnBackend::IsHeadsetConnected() const { return _isHeadsetConnected; }
    bool WiVRnBackend::IsSessionRunning() const { return _isSessionRunning; }
    bool WiVRnBackend::IsPairingEnabled() const { return _isPairingEnabled; }
    std::string WiVRnBackend::GetPairingPin() const { return _pairingPin; }
    std::string WiVRnBackend::GetHeadsetName() const { return _headsetName; }
    std::string WiVRnBackend::GetConfiguration() const { return _configuration; }
    PairedDevicesList WiVRnBackend::GetPairedDevices() const { return _pairedDevices; }
    std::vector<double> WiVRnBackend::GetSupportedRefreshRates() const { return _supportedRefreshRates; }
    bool WiVRnBackend::IsHandTrackingSupported() const { return _isHandTrackingSupported; }
    bool WiVRnBackend::IsEyeTrackingSupported() const { return _isEyeTrackingSupported; }
    bool WiVRnBackend::IsFaceTrackingSupported() const { return _isFaceTrackingSupported; }

    void WiVRnBackend::SetConfiguration(const std::string& json) const
    {
        _proxy.SetProperty("JsonConfiguration", json);
    }

    std::string WiVRnBackend::EnablePairing(const int32_t timeoutSecs) const
    {
        auto [pin] = _proxy.CallMethod<std::string>(
            "EnablePairing",
            5000,
            timeoutSecs
        );

        return pin;
    }

    void WiVRnBackend::DisablePairing() const
    {
        _proxy.CallMethodNoReply("DisablePairing");
    }

    void WiVRnBackend::Disconnect() const
    {
        _proxy.CallMethodNoReply("Disconnect");
    }

    void WiVRnBackend::RevokeKey(const std::string& publicKey) const
    {
        _proxy.CallMethodNoReply("RevokeKey", publicKey);
    }

    void WiVRnBackend::RenameKey(
        const std::string& publicKey,
        const std::string& name) const
    {
        _proxy.CallMethodNoReply("RenameKey", publicKey, name);
    }

    std::string WiVRnBackend::GetBackendName() { return "WiVRnBackend"; }

    std::string WiVRnBackend::StartBackend(Connection& conn)
    {
        using namespace std::chrono_literals;

        const Proxy bus(
            conn,
            DBUS_SERVICE_DBUS,
            ObjectPath(DBUS_PATH_DBUS),
            InterfaceName(DBUS_INTERFACE_DBUS)
        );

        const std::string name = "io.github.wivrn.Server";
        if (std::get<0>(bus.CallMethod<bool>("NameHasOwner", 1000, name)))
            throw std::runtime_error("Another WiVRn server is already running");

        const auto pid = _server.Start(WIVRN_SERVER_PATH);
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (std::chrono::steady_clock::now() < deadline)
        {
            if (_server.WaitFor(25ms))
                throw std::runtime_error("WiVRn exited during startup");

            if (!std::get<0>(bus.CallMethod<bool>("NameHasOwner", 1000, name)))
                continue;

            // Pin calls and subscriptions to this connection, even if a
            // different server subsequently acquires the well-known name.
            const auto [owner] = bus.CallMethod<std::string>("GetNameOwner", 1000, name);
            const auto [ownerPid] = bus.CallMethod<uint32_t>("GetConnectionUnixProcessID", 1000, owner);
            if (ownerPid != static_cast<uint32_t>(pid) || !_server.IsRunning())
                throw std::runtime_error("Unexpected WiVRn D-Bus owner");

            return owner;
        }

        throw std::runtime_error("Timed out waiting for WiVRn on the session bus");
    }

    void WiVRnBackend::HandleBackendStarted()
    {
        if (_isBackendAvailable)
            return;
        _isBackendAvailable = true;
        OnIsBackendAvailableChanged(true);
        Log().Info("Backend started.");
    }

    void WiVRnBackend::HandleBackendStopped()
    {
        if (!_isBackendAvailable)
            return;
        _isBackendAvailable = false;

        HandleHeadsetConnected(false);
        HandleSessionRunning(false);
        HandlePairingEnabled(false);
        HandleHeadsetNameChanged(std::string());
        HandleConfigurationChanged(std::string());
        HandlePairedDevicesChanged({});
        HandleSupportedRefreshRatesChanged({});
        HandleHandTrackingSupported(false);
        HandleEyeTrackingSupported(false);
        HandleFaceTrackingSupported(false);

        OnIsBackendAvailableChanged(false);
        Log().Info("Backend stopped.");
    }

    void WiVRnBackend::HandleHeadsetConnected(const bool connected)
    {
        if (connected == _isHeadsetConnected)
            return;
        _isHeadsetConnected = connected;
        OnIsHeadsetConnectedChanged(_isHeadsetConnected);
    }

    void WiVRnBackend::HandleSessionRunning(const bool sessionRunning)
    {
        if (sessionRunning == _isSessionRunning)
            return;
        _isSessionRunning = sessionRunning;
        OnIsSessionRunningChanged(_isSessionRunning);
    }

    void WiVRnBackend::HandlePairingEnabled(const bool enabled)
    {
        if (enabled == _isPairingEnabled)
            return;
        _isPairingEnabled = enabled;
        RefreshPairingPin();
        OnIsPairingEnabledChanged(_isPairingEnabled);
    }

    void WiVRnBackend::RefreshPairingPin()
    {
        // WiVRn may already be pairing when we connect, or send Pin before PairingEnabled.
        try
        {
            HandlePairingPinChanged(_isPairingEnabled ? _proxy.GetProperty<std::string>("Pin") : std::string());
        }
        catch (const DBusException&)
        {
            HandlePairingPinChanged(std::string());
            Log().Err("Failed to read the WiVRn pairing PIN.");
        }
    }

    void WiVRnBackend::HandlePairingPinChanged(std::string pin)
    {
        if ((!_isPairingEnabled && !pin.empty()) || pin == _pairingPin)
            return;
        _pairingPin = std::move(pin);
        OnPairingPinChanged(_pairingPin);
    }

    void WiVRnBackend::HandleHeadsetNameChanged(std::string name)
    {
        if (name == _headsetName)
            return;
        _headsetName = std::move(name);
        OnHeadsetNameChanged(_headsetName);
    }

    void WiVRnBackend::HandleConfigurationChanged(std::string config)
    {
        if (config == _configuration)
            return;
        _configuration = std::move(config);
        OnConfigurationChanged(_configuration);
    }

    void WiVRnBackend::HandlePairedDevicesChanged(PairedDevicesList devices)
    {
        if (devices == _pairedDevices)
            return;
        _pairedDevices = std::move(devices);
        OnPairedDevicesChanged(_pairedDevices);
    }

    void WiVRnBackend::HandleSupportedRefreshRatesChanged(std::vector<double> refreshRates)
    {
        if (refreshRates == _supportedRefreshRates)
            return;
        _supportedRefreshRates = std::move(refreshRates);
        OnSupportedRefreshRatesChanged(_supportedRefreshRates);
    }

    void WiVRnBackend::HandleHandTrackingSupported(const bool supported)
    {
        if (supported == _isHandTrackingSupported)
            return;
        _isHandTrackingSupported = supported;
        OnHandTrackingSupportedChanged(_isHandTrackingSupported);
    }

    void WiVRnBackend::HandleEyeTrackingSupported(const bool supported)
    {
        if (supported == _isEyeTrackingSupported)
            return;
        _isEyeTrackingSupported = supported;
        OnEyeTrackingSupportedChanged(_isEyeTrackingSupported);
    }

    void WiVRnBackend::HandleFaceTrackingSupported(const bool supported)
    {
        if (supported == _isFaceTrackingSupported)
            return;
        _isFaceTrackingSupported = supported;
        OnFaceTrackingSupportedChanged(_isFaceTrackingSupported);
    }

    void WiVRnBackend::HandleBackendError(const Message& message) const
    {
        const auto [where, msg] = message.GetArgs<std::string, std::string>();
        OnBackendError(where + ": " + msg);
    }

}