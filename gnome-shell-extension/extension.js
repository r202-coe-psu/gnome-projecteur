// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
//
// GNOME Shell part of Projecteur. The Projecteur application (C++) handles the presenter devices
// and publishes its state on D-Bus; this extension draws the spotlight overlay above all windows,
// provides the panel menu and the global "toggle spotlight" shortcut.

import Meta from 'gi://Meta';
import Shell from 'gi://Shell';

import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';

import {ProjecteurClient} from './dbus.js';
import {ProjecteurIndicator} from './indicator.js';
import {SpotlightOverlay} from './overlay.js';

const SCHEMA_ID = 'org.projecteur.Projecteur';
const SHORTCUT_KEY = 'toggle-spotlight-shortcut';

export default class ProjecteurExtension extends Extension {
    enable() {
        // The schema is installed by the Projecteur application; getSettings() throws a
        // descriptive error if it is missing (instead of aborting GNOME Shell).
        this._settings = this.getSettings(SCHEMA_ID);
        this._client = new ProjecteurClient();
        this._overlay = new SpotlightOverlay(this._settings, this._client);

        this._indicator = new ProjecteurIndicator(this, this._client);
        Main.panel.addToStatusArea(this.uuid, this._indicator);

        Main.wm.addKeybinding(SHORTCUT_KEY, this._settings, Meta.KeyBindingFlags.NONE,
            Shell.ActionMode.ALL, () => this._client.toggleSpotlight());
    }

    disable() {
        Main.wm.removeKeybinding(SHORTCUT_KEY);

        this._indicator?.destroy();
        this._indicator = null;
        this._overlay?.destroy();
        this._overlay = null;
        this._client?.destroy();
        this._client = null;
        this._settings = null;
    }
}
