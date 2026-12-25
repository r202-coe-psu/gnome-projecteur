// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
//
// Client for the org.projecteur.Projecteur D-Bus interface of the Projecteur application.

import Gio from 'gi://Gio';
import GLib from 'gi://GLib';

import * as Signals from 'resource:///org/gnome/shell/misc/signals.js';

const BUS_NAME = 'org.projecteur.Projecteur';
const OBJECT_PATH = '/org/projecteur/Projecteur/Control';

const ProjecteurInterface = `
<node>
  <interface name="org.projecteur.Projecteur">
    <property name="TrayVisible" type="b" access="read"/>
    <property name="OverlayEnabled" type="b" access="read"/>
    <property name="SpotlightActive" type="b" access="read"/>
    <property name="ConnectedDevices" type="as" access="read"/>
    <property name="ConnectedDeviceBatteryLevels" type="ai" access="read"/>
    <property name="ConnectedDeviceBatteryStatuses" type="as" access="read"/>
    <property name="Presets" type="as" access="read"/>
    <property name="CurrentPreset" type="s" access="read"/>
    <property name="TimerEnabled" type="b" access="read"/>
    <property name="TimerState" type="s" access="read"/>
    <property name="TimerDurationSeconds" type="i" access="read"/>
    <property name="TimerRemainingSeconds" type="i" access="read"/>
    <method name="SetOverlayEnabled"><arg name="enabled" type="b" direction="in"/></method>
    <method name="SetSpotlightActive"><arg name="active" type="b" direction="in"/></method>
    <method name="LoadPreset">
      <arg name="preset" type="s" direction="in"/>
      <arg name="loaded" type="b" direction="out"/>
    </method>
    <method name="SetTimerEnabled"><arg name="enabled" type="b" direction="in"/></method>
    <method name="StartTimer"/>
    <method name="RestartTimer"/>
    <method name="ResetTimer"/>
    <method name="SetTimerDurationSeconds"><arg name="seconds" type="i" direction="in"/></method>
    <method name="ShowPreferences"/>
    <method name="ShowAbout"/>
    <method name="Quit"/>
  </interface>
</node>`;

const ProjecteurProxy = Gio.DBusProxy.makeProxyWrapper(ProjecteurInterface);

/**
 * Wraps the D-Bus proxy of the Projecteur application. Emits 'changed' whenever a property
 * changes or the application starts or stops.
 */
export class ProjecteurClient extends Signals.EventEmitter {
    constructor() {
        super();
        this._cancellable = new Gio.Cancellable();
        this._proxy = null;

        // Do not auto start: the application grabs presenter devices, it is started explicitly.
        this._proxy = new ProjecteurProxy(Gio.DBus.session, BUS_NAME, OBJECT_PATH,
            (proxy, error) => {
                if (error) {
                    if (!error.matches(Gio.IOErrorEnum, Gio.IOErrorEnum.CANCELLED))
                        console.error(`Projecteur: cannot create D-Bus proxy: ${error.message}`);
                    return;
                }
                this._propertiesChangedId = proxy.connect('g-properties-changed',
                    () => this.emit('changed'));
                this._ownerChangedId = proxy.connect('notify::g-name-owner',
                    () => this.emit('changed'));
                this.emit('changed');
            },
            this._cancellable, Gio.DBusProxyFlags.DO_NOT_AUTO_START);
    }

    destroy() {
        this._cancellable.cancel();
        if (this._proxy) {
            if (this._propertiesChangedId)
                this._proxy.disconnect(this._propertiesChangedId);
            if (this._ownerChangedId)
                this._proxy.disconnect(this._ownerChangedId);
        }
        this._proxy = null;
    }

    get running() {
        return !!this._proxy?.g_name_owner;
    }

    _property(name, fallback) {
        if (!this.running)
            return fallback;
        return this._proxy[name] ?? fallback;
    }

    get trayVisible() { return this._property('TrayVisible', true); }
    get overlayEnabled() { return this._property('OverlayEnabled', false); }
    get spotlightActive() { return this._property('SpotlightActive', false); }
    get connectedDevices() { return this._property('ConnectedDevices', []); }
    get batteryLevels() { return this._property('ConnectedDeviceBatteryLevels', []); }
    get batteryStatuses() { return this._property('ConnectedDeviceBatteryStatuses', []); }
    get presets() { return this._property('Presets', []); }
    get currentPreset() { return this._property('CurrentPreset', ''); }
    get timerEnabled() { return this._property('TimerEnabled', false); }
    get timerState() { return this._property('TimerState', 'idle'); }
    get timerDurationSeconds() { return this._property('TimerDurationSeconds', 0); }
    get timerRemainingSeconds() { return this._property('TimerRemainingSeconds', 0); }

    _call(method, ...args) {
        if (!this.running)
            return;
        this._proxy[`${method}Remote`](...args, (_result, error) => {
            if (error)
                console.warn(`Projecteur: ${method} failed: ${error.message}`);
        });
    }

    setOverlayEnabled(enabled) { this._call('SetOverlayEnabled', enabled); }
    setSpotlightActive(active) { this._call('SetSpotlightActive', active); }
    toggleSpotlight() {
        if (this.overlayEnabled)
            this.setSpotlightActive(!this.spotlightActive);
    }

    loadPreset(preset) { this._call('LoadPreset', preset); }
    setTimerEnabled(enabled) { this._call('SetTimerEnabled', enabled); }
    startTimer() { this._call('StartTimer'); }
    restartTimer() { this._call('RestartTimer'); }
    resetTimer() { this._call('ResetTimer'); }
    showPreferences() { this._call('ShowPreferences'); }
    quit() { this._call('Quit'); }

    /** Start the application as a background service (D-Bus activation). */
    start() {
        Gio.DBus.session.call('org.freedesktop.DBus', '/org/freedesktop/DBus',
            'org.freedesktop.DBus', 'StartServiceByName',
            new GLib.Variant('(su)', [BUS_NAME, 0]), null,
            Gio.DBusCallFlags.NONE, -1, null, (connection, result) => {
                try {
                    connection.call_finish(result);
                } catch (e) {
                    console.error(`Projecteur: cannot start the application: ${e.message}`);
                }
            });
    }
}
