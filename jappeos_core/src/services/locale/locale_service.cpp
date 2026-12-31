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

#include "locale_service.h"

#include <xkbcommon/xkbregistry.h>
#include <fstream>
#include <sstream>
#include <unicode/locid.h>
#include "../../utils/dbus_utils.h"

namespace JappeStudios::JappeOS::JappeOSCore::Services::Locale
{

    LocaleService::LocaleService(ServiceManager* serviceManager,
                                 Connection* conn) :
                                 Service(serviceManager, conn),
                                 _object(*_conn, GetBaseObjectPath()),
                                 _iface(_object.CreateInterface(GetBaseInterface())),
                                 _proxyLocale1(*_conn,
                                     "org.freedesktop.locale1",
                                     ObjectPath("/org/freedesktop/locale1"),
                                     InterfaceName("org.freedesktop.locale1")),
                                 _proxyTimedate1(*_conn,
                                     "org.freedesktop.timedate1",
                                     ObjectPath("/org/freedesktop/timedate1"),
                                     InterfaceName("org.freedesktop.timedate1"))
    {
        _iface.RegisterProperty<std::string>(
            JOSLC_PROP_LOCALE, [&]{ return GetLocale(); }
        );

        _iface.RegisterProperty<std::string>(
            JOSLC_PROP_TIMEZONE, [&]{ return GetTimezone(); }
        );

        _iface.RegisterProperty<std::string>(
            JOSLC_PROP_KEYBOARD_LAYOUT, [&]{ return GetKeyboardLayout(); }
        );

        _iface.RegisterProperty<std::string>(
            JOSLC_PROP_KEYBOARD_LAYOUT_VARIANT, [&]{ return GetKeyboardLayoutVariant(); }
        );

        _iface.RegisterMethod("GetLocales", [&](const auto& m) { OnGetLocales(m); });
        _iface.RegisterMethod("SetLocale", [&](const auto& m) { OnSetLocale(m); });
        _iface.RegisterMethod("GetTimezones", [&](const auto& m) { OnGetTimezones(m); });
        _iface.RegisterMethod("SetTimezone", [&](const auto& m) { OnSetTimezone(m); });
        _iface.RegisterMethod("GetKeyboardLayoutInfo", [&](const auto& m) { OnGetKeyboardLayoutInfo(m); });
        _iface.RegisterMethod("GetKeyboardLayouts", [&](const auto& m) { OnGetKeyboardLayouts(m); });
        _iface.RegisterMethod("GetKeyboardLayoutVariants", [&](const auto& m) { OnGetKeyboardLayoutVariants(m); });
        _iface.RegisterMethod("SetKeyboardLayout", [&](const auto& m) { OnSetKeyboardLayout(m); });

        RegisterKeyboardLayouts();
        DiscoverLocales();

        try
        {
            const std::vector<std::string> fallbacks { "en_US.UTF-8", "C.UTF-8" };
            const auto currLocale = GetLocale();
            if (!ListLocales().contains(currLocale))
            {
                Log().Notice("Current locale `" + currLocale + "` was not found. Applying fallback locale.");
                for (const auto& locale : fallbacks)
                {
                    try { SetLocale(locale); break; }
                    catch (const std::exception& e)
                        { Log().Warn("Failed to apply fallback locale " + locale + ": " + e.what()); }
                    catch (...)
                        { Log().Warn("Failed to apply fallback locale " + locale + "."); }
                }
            }
        }
        catch (const std::exception& e)
        {
            Log().Err("Failed to check initial locale validity: " + std::string(e.what()));
        }
        catch (...)
        {
            Log().Err("Failed to check initial locale validity.");
        }

        _subLocaleChanged = std::make_unique<SignalSubscription>(
            _proxyLocale1.SubscribePropertyChanged<std::vector<std::string>>(
                "Locale",
                [&](const std::vector<std::string>& val)
                {
                    const auto locale = ReadFreedesktopLocale(val);
                    _currentLocale = locale;
                    EmitLocaleChanged(locale);
                },
                [this] {
                    _currentLocale.clear();
                    Utils::DBusUtils::EmitPropertyInvalidated(*_conn, _iface, JOSLC_PROP_LOCALE);
                }
            )
        );

        _subTimezoneChanged = std::make_unique<SignalSubscription>(
            _proxyTimedate1.SubscribePropertyChanged<std::string>(
                "Timezone",
                [&](const std::string& val) { EmitTimezoneChanged(val); },
                [this] { Utils::DBusUtils::EmitPropertyInvalidated(*_conn, _iface, JOSLC_PROP_TIMEZONE); }
            )
        );

        _subKeyboardLayoutChanged = std::make_unique<SignalSubscription>(
            _proxyLocale1.SubscribePropertyChanged<std::string>(
                "X11Layout",
                [&](const std::string& val) { EmitKeyboardLayoutChanged(val); },
                [this] { Utils::DBusUtils::EmitPropertyInvalidated(*_conn, _iface, JOSLC_PROP_KEYBOARD_LAYOUT); }
            )
        );

        _subKeyboardLayoutVariantChanged = std::make_unique<SignalSubscription>(
            _proxyLocale1.SubscribePropertyChanged<std::string>(
                "X11Variant",
                [&](const std::string& val) { EmitKeyboardLayoutVariantChanged(val); },
                [this] { Utils::DBusUtils::EmitPropertyInvalidated(*_conn, _iface, JOSLC_PROP_KEYBOARD_LAYOUT_VARIANT); }
            )
        );
    }

    LocaleService::~LocaleService() = default;

    const std::map<std::string, std::string>& LocaleService::ListLocales() { return _locales; }

    std::vector<std::string> LocaleService::ListTimezones() const
    {
        const auto [timezones] = _proxyTimedate1.CallMethod<std::vector<std::string>>("ListTimezones");
        return timezones;
    }

    std::string LocaleService::GetLocale()
    {
        if (!_currentLocale.empty())
            return _currentLocale;

        const auto locales = _proxyLocale1.GetProperty<std::vector<std::string>>("Locale");
        _currentLocale = ReadFreedesktopLocale(locales);
        return _currentLocale;
    }

    std::string LocaleService::GetTimezone() const
    {
        const auto timezone = _proxyTimedate1.GetProperty<std::string>("Timezone");
        return timezone;
    }

    std::string LocaleService::GetKeyboardLayout() const
    {
        return _proxyLocale1.GetProperty<std::string>("X11Layout");
    }

    std::string LocaleService::GetKeyboardLayoutVariant() const
    {
        return _proxyLocale1.GetProperty<std::string>("X11Variant");
    }

    void LocaleService::SetLocale(const std::string& locale) const
    {
        const std::vector<std::string> localeSettings{
            "LANG=" + locale
        };

        _proxyLocale1.CallMethodNoReply("SetLocale", localeSettings, false);
    }

    void LocaleService::SetTimezone(const std::string& timezone, const bool interactive) const
    {
        _proxyTimedate1.CallMethodNoReply("SetTimezone", timezone, interactive);
    }

    void LocaleService::SetKeyboardLayout(
        const std::string& layout,
        const std::string& variant,
        const bool interactive) const
    {
        const auto it = _keyboardLayouts.find(layout);
        if (it == _keyboardLayouts.end() || !std::get<1>(it->second).contains(variant))
            throw DBusException(DBUS_ERROR_INVALID_ARGS, "Unknown keyboard layout or variant");

        const auto model = _proxyLocale1.GetProperty<std::string>("X11Model");
        const auto options = _proxyLocale1.GetProperty<std::string>("X11Options");
        _proxyLocale1.CallMethodNoReply("SetX11Keyboard", layout, model, variant, options, true, interactive);
    }

    void LocaleService::OnGetLocales(const Message& message) const
    {
        auto msg = Message::CreateMethodReturn(message);
        msg.SetArgs(_locales);
        msg.Send(*_conn);
    }

    void LocaleService::OnSetLocale(const Message& message) const
    {
        const auto [locale, interactive] = message.GetArgs<std::string, bool>();
        // TODO: Implement auth and interactive
        SetLocale(locale);
        Message::CreateMethodReturn(message).Send(*_conn);
    }

    void LocaleService::OnGetTimezones(const Message& message) const
    {
        auto msg = Message::CreateMethodReturn(message);
        msg.SetArgs(ListTimezones());
        msg.Send(*_conn);
    }

    void LocaleService::OnSetTimezone(const Message& message) const
    {
        const auto [timezone, interactive] = message.GetArgs<std::string, bool>();
        SetTimezone(timezone, interactive);
        Message::CreateMethodReturn(message).Send(*_conn);
    }

    void LocaleService::OnGetKeyboardLayoutInfo(const Message& message) const
    {
        auto reply = Message::CreateMethodReturn(message);
        reply.SetArgs(_keyboardLayouts);
        reply.Send(*_conn);
    }

    void LocaleService::OnGetKeyboardLayouts(const Message& message) const
    {
        Labels labels;
        for (const auto& [id, info] : _keyboardLayouts)
            labels.emplace(id, std::get<0>(info));

        auto reply = Message::CreateMethodReturn(message);
        reply.SetArgs(labels);
        reply.Send(*_conn);
    }

    void LocaleService::OnGetKeyboardLayoutVariants(const Message& message) const
    {
        const auto [layout] = message.GetArgs<std::string>();
        const auto it = _keyboardLayouts.find(layout);

        if (it == _keyboardLayouts.end())
            throw DBusException(DBUS_ERROR_INVALID_ARGS, "Unknown keyboard layout");

        std::vector<std::string> ids;
        for (const auto& [id, label] : std::get<1>(it->second))
            ids.push_back(id);

        auto reply = Message::CreateMethodReturn(message);
        reply.SetArgs(ids);
        reply.Send(*_conn);
    }

    void LocaleService::OnSetKeyboardLayout(const Message& message) const
    {
        if (_conn->GetUnixUser(message.GetSender()) != 0)
            throw DBusException(DBUS_ERROR_ACCESS_DENIED, "Changing the system keyboard requires root");

        const auto [layout, variant, interactive] = message.GetArgs<std::string, std::string, bool>();
        SetKeyboardLayout(layout, variant, interactive);
        Message::CreateMethodReturn(message).Send(*_conn);
    }

    void LocaleService::EmitLocaleChanged(const std::string& locale) const
    {
        try
        {
            OnLocaleChanged(locale);
        }
        catch (const std::exception& e)
        {
            Log().Err("OnLocaleChanged event handler failed with an error: " + std::string(e.what()));
        }
        Utils::DBusUtils::EmitPropertyChanged(*_conn, _iface, JOSLC_PROP_LOCALE, locale);
    }

    void LocaleService::EmitTimezoneChanged(const std::string& timezone) const
    {
        try
        {
            OnTimezoneChanged(timezone);
        }
        catch (const std::exception& e)
        {
            Log().Err("OnTimezoneChanged event handler failed with an error: " + std::string(e.what()));
        }
        Utils::DBusUtils::EmitPropertyChanged(*_conn, _iface, JOSLC_PROP_TIMEZONE, timezone);
    }

    void LocaleService::EmitKeyboardLayoutChanged(const std::string& layout) const
    {
        try
        {
            OnKeyboardLayoutChanged(layout);
        }
        catch (const std::exception& e)
        {
            Log().Err("OnKeyboardLayoutChanged event handler failed with an error: " + std::string(e.what()));
        }
        Utils::DBusUtils::EmitPropertyChanged(*_conn, _iface, JOSLC_PROP_KEYBOARD_LAYOUT, layout);
    }

    void LocaleService::EmitKeyboardLayoutVariantChanged(const std::string& variant) const
    {
        try
        {
            OnKeyboardLayoutVariantChanged(variant);
        }
        catch (const std::exception& e)
        {
            Log().Err("OnKeyboardLayoutVariantChanged event handler failed with an error: " + std::string(e.what()));
        }
        Utils::DBusUtils::EmitPropertyChanged(*_conn, _iface, JOSLC_PROP_KEYBOARD_LAYOUT_VARIANT, variant);
    }

    void LocaleService::RegisterKeyboardLayouts()
    {
        std::unique_ptr<rxkb_context, decltype(&rxkb_context_unref)> registry(
            rxkb_context_new(RXKB_CONTEXT_NO_FLAGS),
            rxkb_context_unref);

        if (!registry || !rxkb_context_parse_default_ruleset(registry.get()))
            throw std::runtime_error("Cannot load XKB layout registry");

        for (auto* entry = rxkb_layout_first(registry.get()); entry; entry = rxkb_layout_next(entry))
        {
            const auto* id = rxkb_layout_get_name(entry);
            const auto* variant = rxkb_layout_get_variant(entry);
            const auto* description = rxkb_layout_get_description(entry);
            auto& [name, variants] = _keyboardLayouts[id];

            if (variant)
            {
                variants.emplace(variant, description ? description : variant);
            }
            else
            {
                name = description ? description : id;
                variants.emplace("", "Default");
            }
        }

    }

    void LocaleService::DiscoverLocales()
    {
        constexpr auto path = "/usr/share/i18n/SUPPORTED";
        std::ifstream catalog(path);
        if (!catalog)
            throw std::runtime_error(std::string("Cannot open locale catalog ") + path);

        std::map<std::string, std::string> discovered;
        std::string line;
        while (std::getline(catalog, line))
        {
            std::istringstream entry(line);
            std::string locale, charset;
            if (entry >> locale >> charset && locale.front() != '#' && charset == "UTF-8")
                discovered.emplace(locale, GetLocaleDisplayName(locale));
        }

        if (catalog.bad() || discovered.empty())
            throw std::runtime_error(std::string("Cannot read UTF-8 locales from ") + path);

        _locales = std::move(discovered);
    }

    std::string LocaleService::GetLocaleDisplayName(const std::string& locale)
    {
        const icu::Locale loc = icu::Locale::createCanonical(locale.c_str());

        if (loc.isBogus())
        {
            return locale;
        }

        icu::UnicodeString displayName;
        loc.getDisplayName(displayName);

        std::string converted;
        displayName.toUTF8String(converted);

        if (converted.empty() || converted == loc.getName())
        {
            converted = locale;
        }

        return converted;
    }

    std::string LocaleService::ReadFreedesktopLocale(const std::vector<std::string>& locales)
    {
        for (const auto& entry : locales)
        {
            constexpr auto prefix = "LANG=";

            if (entry.rfind(prefix, 0) == 0)
                return entry.substr(strlen(prefix));
        }

        throw std::runtime_error("LANG not found in locale data received from org.freedesktop.locale1");
    }

}
