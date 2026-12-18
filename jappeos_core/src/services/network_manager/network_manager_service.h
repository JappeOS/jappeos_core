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
#include "network_connection_def.h"
#include "network_device_def.h"
#include "../service.h"
#include "../../event.h"

typedef struct _NMClient NMClient;
typedef struct _NMDevice NMDevice;
typedef struct _NMDeviceWifi NMDeviceWifi;
typedef struct _NMActiveConnection NMActiveConnection;
typedef struct _NMAccessPoint NMAccessPoint;

namespace JappeStudios::JappeOS::JappeOSCore::Services::NetworkManager
{
    class NetworkDevice;
    class NetworkWifiDevice;
    class NetworkConnection;

    // NOTE: libnm is used only inside NetworkManagerService, never inside device classes.
    class NetworkManagerService : public Service
    {
    public:
        Event<const ObjectPath&> OnConnectionAdded;
        Event<const ObjectPath&> OnConnectionRemoved;

        NetworkManagerService(ServiceManager* serviceManager, Connection* conn);
        ~NetworkManagerService() override;
        [[nodiscard]] std::string GetName() const override { return "NetworkManagerService"; }

        [[nodiscard]] std::vector<ObjectPath> ListDevices() const;
        [[nodiscard]] std::vector<ObjectPath> ListConnections() const;
        void WifiScan(NetworkWifiDevice& dev, const Message& message);
        void WifiConnect(NetworkWifiDevice& dev,
                         const std::string& ssid,
                         const std::string& security,
                         const std::string& secret,
                         const Message& message);
        void WifiDisconnect(NetworkWifiDevice& dev, const Message& message);
        void EthernetSetEnabled(NetworkDevice& dev, bool enabled, const Message& message);
        void WifiSetEnabled(NetworkWifiDevice& dev, bool enabled, const Message& message);

    private:
        struct PendingWifiConnectRequest
        {
            uint64_t   requestId;
            ObjectPath devicePath;
            bool       saveOnSuccess;
        };

        Object     _object;
        Interface& _iface;
        NMClient*  _nmClient = nullptr;
        std::unordered_map<ObjectPath, std::unique_ptr<NetworkDevice>, ObjectPathHash>     _devices;
        std::unordered_map<ObjectPath, std::unique_ptr<NetworkConnection>, ObjectPathHash> _connections;
        std::unordered_map<std::string, PendingWifiConnectRequest> _pendingWifiConnectRequests;
        uint64_t _nextWifiConnectRequestId = 1;

        std::unique_ptr<SignalSubscription> _subNameOwnerChanged;

        void RequireManagedSession(const Message& message) const;
        void RequireControlAccess(const Message& message) const;

        void OnListDevices(const Message& message) const;
        void EmitDeviceAdded(const ObjectPath& path);
        void EmitDeviceRemoved(const ObjectPath& path);

        void OnNameOwnerChanged(const Message& msg);
        void OnNetworkManagerAppeared();
        void OnNetworkManagerDisappeared();
        void TryInitNetworkManager();
        void DiscoverDevices();
        void SubscribeToNmSignals();

        void SubscribeToDeviceSignals(NMDevice* nmDev);
        void AddDevice(NMDevice* nmDev);
        void RemoveDevice(NMDevice* nmDev);
        void OnDeviceStateChanged(NMDevice* nmDev);
        void OnDeviceManagedChanged(NMDevice* nmDev);
        void OnDeviceActiveConnectionChanged(NMDevice* nmDev);
        ObjectPath GetDeviceObjectPath(NMDevice* nmDev);
        NetworkDevice* FindDevice(NMDevice* nmDev);
        void OnDeviceInterfaceChanged(NMDevice* nmDev);
        NMDeviceWifi* FindWifiDeviceForConnection(const NetworkConnection& conn) const;

        void EnsureConnectionObject(NMDevice* nmDev, NMActiveConnection* ac, const ObjectPath& path);
        void RemoveConnection(NMActiveConnection* ac);
        void SubscribeToActiveConnectionSignals(NMActiveConnection* ac);
        void SubscribeToWifiSignalStrength(NMDeviceWifi* nmDev, NetworkConnection& conn);
        NetworkConnection* FindConnection(NMActiveConnection* ac);
        void TrackPendingWifiConnectRequest(NMActiveConnection* ac,
                                            uint64_t requestId,
                                            const ObjectPath& devicePath,
                                            bool saveOnSuccess);
        void ResolvePendingWifiConnectRequest(NMActiveConnection* ac, bool removed = false);
        void FailPendingWifiConnectRequestsForDevice(const ObjectPath& devicePath,
                                                     const std::string& reasonCode,
                                                     const std::string& reasonMessage);
        void FailAllPendingWifiConnectRequests(const std::string& reasonCode,
                                               const std::string& reasonMessage);
        void EmitWifiConnectResult(const ObjectPath& devicePath,
                                   uint64_t requestId,
                                   bool success,
                                   const std::string& reasonCode,
                                   const std::string& reasonMessage);
        void OnActiveConnectionStateChanged(NMActiveConnection* ac);
        void OnActiveConnectionIpChanged(NMActiveConnection* ac);
        void OnAccessPointStrengthChanged(NMAccessPoint* ap);
        void UpdateConnectionIpInfo(NMActiveConnection* ac, NetworkConnection& conn);
        void UpdateConnectionSignalStrength(NMDeviceWifi* nmDev, NetworkConnection& conn);
        NetworkConnection* FindConnectionByAccessPoint(NMAccessPoint* ap);

        void SyncWifiAccessPoints(NMDeviceWifi* nmDev, NetworkWifiDevice& dev);
        void OnWifiDeviceAccessPointsChanged(NMDeviceWifi* nmDev);
        void OnWifiDeviceActiveAccessPointChanged(NMDeviceWifi* nmDev);

    private:
        static std::string DeviceTypeToString(unsigned int t);
        static std::string DeviceStateToString(unsigned int s);
        static std::string ActiveConnectionStateToString(unsigned int s);

        // TODO: Maybe use something better than this method to send NM interface names (and other names) over D-Bus.
        /**
         * @brief Converts NetworkManager UUIDs and interface names to valid object paths.
         * @param s The NM interface of UUID to convert
         * @return A valid ObjectPath segment
         */
        static std::string EncodeForObjectPath(const std::string_view s)
        {
            std::string out;
            for (const unsigned char c : s)
            {
                if (std::isalnum(c) || c == '_')
                    out += c;
                else
                {
                    char buf[4];
                    std::snprintf(buf, sizeof(buf), "_%02X", c);
                    out += buf;
                }
            }
            return out;
        }
    };
}
