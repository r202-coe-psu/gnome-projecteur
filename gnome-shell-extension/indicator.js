// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
//
// Panel menu of Projecteur: connected presenters, spotlight, presets and presentation timer.

import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import GObject from 'gi://GObject';
import St from 'gi://St';

import {gettext as _, ngettext} from 'resource:///org/gnome/shell/extensions/extension.js';
import * as PanelMenu from 'resource:///org/gnome/shell/ui/panelMenu.js';
import * as PopupMenu from 'resource:///org/gnome/shell/ui/popupMenu.js';

const TIMER_WARNING_SECONDS = 5 * 60;
const TIMER_URGENT_SECONDS = 60;

/**
 * @param {number} level - battery level in percent, -1 if unknown
 * @param {string} status - battery status name from the Projecteur D-Bus interface
 * @returns {string} human readable battery text
 */
function batteryText(level, status) {
    switch (status) {
    case 'invalid-battery': return _('Battery error');
    case 'thermal-error': return _('Battery temperature error');
    case 'charging-error': return _('Battery charging error');
    }
    if (level < 0)
        return '';

    const states = {
        'charging': _('Charging'),
        'almost-full': _('Almost full'),
        'full': _('Full'),
        'slow-charging': _('Charging slowly'),
        'discharging': _('Discharging'),
    };
    const state = states[status];
    return state
        ? _('Battery: %d%% (%s)').format(level, state)
        : _('Battery: %d%%').format(level);
}

/**
 * @param {number} level - battery level in percent
 * @param {string} status - battery status name
 * @returns {string} symbolic icon name
 */
function batteryIcon(level, status) {
    if (status.endsWith('error') || status === 'invalid-battery')
        return 'battery-missing-symbolic';
    const rounded = Math.min(100, Math.max(0, Math.round(level / 10) * 10));
    const charging = status === 'charging' || status === 'slow-charging' ? '-charging' : '';
    return `battery-level-${rounded}${charging}-symbolic`;
}

/**
 * @param {number} seconds - duration
 * @returns {string} "m:ss"
 */
function formatDuration(seconds) {
    const s = Math.max(0, seconds);
    return `${Math.floor(s / 60)}:${String(s % 60).padStart(2, '0')}`;
}

export const ProjecteurIndicator = GObject.registerClass(
class ProjecteurIndicator extends PanelMenu.Button {
    _init(extension, client) {
        super._init(0.5, _('Projecteur'));
        this._client = client;

        const box = new St.BoxLayout({style_class: 'panel-status-indicators-box'});
        this._icon = new St.Icon({
            gicon: Gio.icon_new_for_string(`${extension.path}/icons/projecteur-symbolic.svg`),
            style_class: 'system-status-icon',
        });
        box.add_child(this._icon);
        this._badge = new St.Label({
            style_class: 'projecteur-indicator-badge',
            y_align: Clutter.ActorAlign.CENTER,
            visible: false,
        });
        box.add_child(this._badge);
        this.add_child(box);

        this._buildMenu();
        this._clientChangedId = this._client.connect('changed', () => this._sync());
        this._sync();
    }

    _onDestroy() {
        if (this._clientChangedId) {
            this._client.disconnect(this._clientChangedId);
            this._clientChangedId = 0;
        }
        super._onDestroy();
    }

    // ---------------------------------------------------------------------------------------------
    _buildMenu() {
        // --- not running
        this._notRunningSection = new PopupMenu.PopupMenuSection();
        const notRunning = new PopupMenu.PopupMenuItem(_('Projecteur is not running'),
            {reactive: false});
        this._notRunningSection.addMenuItem(notRunning);
        this._notRunningSection.addAction(_('Start Projecteur'), () => this._client.start());
        this.menu.addMenuItem(this._notRunningSection);

        // --- running
        this._runningSection = new PopupMenu.PopupMenuSection();
        this.menu.addMenuItem(this._runningSection);

        this._devicesSection = new PopupMenu.PopupMenuSection();
        this._runningSection.addMenuItem(this._devicesSection);
        this._runningSection.addMenuItem(new PopupMenu.PopupSeparatorMenuItem(_('Spotlight')));

        this._overlaySwitch = new PopupMenu.PopupSwitchMenuItem(_('Spotlight Overlay'), false);
        this._overlaySwitch.connect('toggled', (_item, state) => this._client.setOverlayEnabled(state));
        this._runningSection.addMenuItem(this._overlaySwitch);

        this._testSwitch = new PopupMenu.PopupSwitchMenuItem(_('Show Spotlight'), false);
        this._testSwitch.connect('toggled', (_item, state) => this._client.setSpotlightActive(state));
        this._runningSection.addMenuItem(this._testSwitch);

        this._presetsMenu = new PopupMenu.PopupSubMenuMenuItem(_('Preset'));
        this._runningSection.addMenuItem(this._presetsMenu);

        // --- presentation timer
        this._runningSection.addMenuItem(new PopupMenu.PopupSeparatorMenuItem(_('Presentation Timer')));
        this._timerSwitch = new PopupMenu.PopupSwitchMenuItem(_('Start on Next Slide'), false);
        this._timerSwitch.connect('toggled', (_item, state) => this._client.setTimerEnabled(state));
        this._runningSection.addMenuItem(this._timerSwitch);

        this._timerStatus = new PopupMenu.PopupMenuItem('', {reactive: false});
        this._runningSection.addMenuItem(this._timerStatus);
        this._timerStartItem = this._runningSection.addAction(_('Start Now'), () => {
            if (!this._client.timerEnabled)
                this._client.setTimerEnabled(true);
            this._client.restartTimer();
        });
        this._timerResetItem = this._runningSection.addAction(_('Reset Timer'),
            () => this._client.resetTimer());

        this._runningSection.addMenuItem(new PopupMenu.PopupSeparatorMenuItem());
        this._runningSection.addAction(_('Preferences'), () => this._client.showPreferences());
        this._runningSection.addAction(_('Quit Projecteur'), () => this._client.quit());
    }

    // ---------------------------------------------------------------------------------------------
    _sync() {
        const client = this._client;
        const running = client.running;

        this.visible = !running || client.trayVisible;
        this._notRunningSection.actor.visible = !running;
        this._runningSection.actor.visible = running;
        this._icon.opacity = running ? 255 : 128;

        if (!running) {
            this._badge.visible = false;
            return;
        }

        this._syncDevices();
        this._overlaySwitch.setToggleState(client.overlayEnabled);
        this._testSwitch.setToggleState(client.spotlightActive);
        this._testSwitch.setSensitive(client.overlayEnabled);
        this._syncPresets();
        this._syncTimer();
    }

    _syncDevices() {
        this._devicesSection.removeAll();
        const devices = this._client.connectedDevices;
        const levels = this._client.batteryLevels;
        const statuses = this._client.batteryStatuses;

        this._devicesSection.addMenuItem(new PopupMenu.PopupSeparatorMenuItem(
            ngettext('Connected Presenter', 'Connected Presenters', Math.max(1, devices.length))));

        if (devices.length === 0) {
            this._devicesSection.addMenuItem(new PopupMenu.PopupMenuItem(
                _('No compatible presenter connected'), {reactive: false}));
            return;
        }

        devices.forEach((name, i) => {
            const level = levels[i] ?? -1;
            const status = statuses[i] ?? '';
            const item = new PopupMenu.PopupImageMenuItem(name, 'input-mouse-symbolic',
                {reactive: false});
            const battery = batteryText(level, status);
            if (battery) {
                const batteryLabel = new St.Label({
                    text: battery,
                    style_class: 'projecteur-battery-label',
                    x_expand: true,
                    x_align: Clutter.ActorAlign.END,
                    y_align: Clutter.ActorAlign.CENTER,
                });
                item.add_child(batteryLabel);
                if (level >= 0 || status.endsWith('error')) {
                    item.add_child(new St.Icon({
                        icon_name: batteryIcon(level, status),
                        style_class: 'popup-menu-icon',
                    }));
                }
            }
            this._devicesSection.addMenuItem(item);
        });
    }

    _syncPresets() {
        const presets = this._client.presets;
        const current = this._client.currentPreset;
        this._presetsMenu.label.text = current
            ? _('Preset: %s').format(current) : _('Preset: Custom');
        this._presetsMenu.visible = presets.length > 0;

        this._presetsMenu.menu.removeAll();
        for (const preset of presets) {
            const item = this._presetsMenu.menu.addAction(preset, () => this._client.loadPreset(preset));
            item.setOrnament(preset === current ? PopupMenu.Ornament.CHECK : PopupMenu.Ornament.NONE);
        }
    }

    _syncTimer() {
        const client = this._client;
        const state = client.timerState;
        const remaining = client.timerRemainingSeconds;

        this._timerSwitch.setToggleState(client.timerEnabled);
        if (state === 'running')
            this._timerStatus.label.text = _('Running — %s left').format(formatDuration(remaining));
        else if (state === 'completed')
            this._timerStatus.label.text = _('Time’s up');
        else if (client.timerEnabled)
            this._timerStatus.label.text = _('Ready — starts on the next button press (%s)').format(formatDuration(remaining));
        else
            this._timerStatus.label.text = _('Duration: %s').format(formatDuration(client.timerDurationSeconds));

        this._timerStartItem.label.text = state === 'idle' ? _('Start Now') : _('Restart');
        this._timerResetItem.visible = state !== 'idle';

        // Badge with the remaining minutes, colored when the time is running out
        const showBadge = state === 'running' || state === 'completed';
        this._badge.visible = showBadge;
        if (showBadge) {
            this._badge.text = state === 'completed' ? '0' : String(Math.ceil(remaining / 60));
            this._badge.remove_style_class_name('warning');
            this._badge.remove_style_class_name('urgent');
            if (state === 'completed' || remaining < TIMER_URGENT_SECONDS)
                this._badge.add_style_class_name('urgent');
            else if (remaining <= TIMER_WARNING_SECONDS)
                this._badge.add_style_class_name('warning');
        }
    }
});
