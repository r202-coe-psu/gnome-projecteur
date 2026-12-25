// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
//
// The spotlight overlay: shade, spot shape, border, laser dot and live zoom, drawn above
// everything else on the stage and invisible to input (clicks go to the windows below).

import Cairo from 'cairo';
import Clutter from 'gi://Clutter';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';
import Shell from 'gi://Shell';
import St from 'gi://St';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';

import {DiffuseDotEffect, DotTrailEffect, TRAIL_POINTS, ZoomEffect} from './effects.js';
import {appendShapePath, shapeFromSettings} from './shapes.js';

const FADE_IN_MS = 80;
const FADE_OUT_MS = 150;
const MIN_SPOT_SIZE = 50;
const TRAIL_INTERVAL_MS = 24;
const DOT_ANIMATION_INTERVAL_MS = 33;
const TRAIL_RESET_DISTANCE_SQUARED = 300 * 300;
const CURSOR_SIZE = 32;

// Settings that do not change the look of the overlay
const NON_OVERLAY_KEYS = new Set([
    'presets', 'device-settings', 'presentation-timer-enabled',
    'presentation-timer-duration-seconds', 'toggle-spotlight-shortcut',
]);

/**
 * @param {string} hex - '#rrggbb'
 * @returns {number[]} [r, g, b] in 0..1
 */
function parseColor(hex) {
    const m = /^#?([0-9a-f]{2})([0-9a-f]{2})([0-9a-f]{2})$/i.exec(hex.trim());
    if (!m)
        return [1, 0, 0];
    return [parseInt(m[1], 16) / 255, parseInt(m[2], 16) / 255, parseInt(m[3], 16) / 255];
}

/**
 * @param {number[]} rgb - [r, g, b] in 0..1
 * @param {number} alpha - 0..1
 * @returns {string} CSS color
 */
function cssColor(rgb, alpha) {
    const [r, g, b] = rgb.map(c => Math.round(c * 255));
    return `rgba(${r}, ${g}, ${b}, ${alpha.toFixed(3)})`;
}

export class SpotlightOverlay {
    constructor(settings, client) {
        this._settings = settings;
        this._client = client;
        this._cursorTracker = global.backend.get_cursor_tracker();
        this._visible = false;
        this._cursorInhibited = false;
        this._monitorIndex = -1;
        this._pointer = [0, 0];
        this._trailPoints = [];
        this._timers = [];

        this._root = new Clutter.Actor({name: 'projecteur-overlay', reactive: false, visible: false,
            opacity: 0});
        global.stage.add_child(this._root);
        // Never pick the overlay: input goes to the windows below.
        Shell.util_set_hidden_from_pick(this._root, true);

        // Shade of the monitors without the spotlight (multi-screen overlay)
        this._otherMonitorShades = [];

        // The monitor with the spotlight
        this._monitorGroup = new Clutter.Actor({clip_to_allocation: true});
        this._root.add_child(this._monitorGroup);

        this._shadeRects = Array.from({length: 4}, () => {
            const rect = new St.Widget();
            this._monitorGroup.add_child(rect);
            return rect;
        });

        this._spot = new Clutter.Actor();
        this._monitorGroup.add_child(this._spot);

        // Live zoom: a 1:1 clone of the UI around the pointer, magnified and masked by the shader
        this._zoomGroup = new Clutter.Actor({clip_to_allocation: true});
        this._uiClone = new Clutter.Clone({source: Main.uiGroup});
        this._zoomGroup.add_child(this._uiClone);
        this._zoomEffect = new ZoomEffect();
        this._zoomGroup.add_effect(this._zoomEffect);
        this._spot.add_child(this._zoomGroup);

        // Shade inside the spot square (outside of the shape) and the border
        this._canvas = new St.DrawingArea();
        this._canvas.connect('repaint', area => this._paintSpot(area));
        this._spot.add_child(this._canvas);

        this._trail = new St.Widget();
        this._trailEffect = new DotTrailEffect();
        this._trail.add_effect(this._trailEffect);
        this._monitorGroup.add_child(this._trail);

        this._solidDot = new St.Widget();
        this._monitorGroup.add_child(this._solidDot);

        this._diffuseDot = new St.Widget();
        this._diffuseEffect = new DiffuseDotEffect();
        this._diffuseDot.add_effect(this._diffuseEffect);
        this._monitorGroup.add_child(this._diffuseDot);

        this._cursorArea = new St.DrawingArea({width: CURSOR_SIZE, height: CURSOR_SIZE});
        this._cursorArea.connect('repaint', area => this._paintCursor(area));
        this._monitorGroup.add_child(this._cursorArea);

        this._settingsChangedId = this._settings.connect('changed', (_s, key) => {
            if (key === 'overlay-disabled')
                this._sync();
            else if (!NON_OVERLAY_KEYS.has(key))
                this._applySettings();
        });
        this._clientChangedId = this._client.connect('changed', () => this._sync());
        this._monitorsChangedId = Main.layoutManager.connect('monitors-changed', () => {
            this._monitorIndex = -1;
            this._applySettings();
        });

        this._applySettings();
        this._sync();
    }

    destroy() {
        this._stopTracking();
        this._settings.disconnect(this._settingsChangedId);
        this._client.disconnect(this._clientChangedId);
        Main.layoutManager.disconnect(this._monitorsChangedId);
        this._root.destroy();
        this._root = null;
    }

    // ---------------------------------------------------------------------------------------------
    _sync() {
        const show = this._client.running && this._client.spotlightActive &&
            !this._settings.get_boolean('overlay-disabled');
        if (show === this._visible)
            return;

        this._visible = show;
        if (show)
            this._show();
        else
            this._hide();
    }

    _show() {
        global.stage.set_child_above_sibling(this._root, null);
        this._monitorIndex = -1;
        this._trailPoints = [];
        this._updatePosition();

        this._positionChangedId = this._cursorTracker.connect('position-invalidated',
            () => this._queuePositionUpdate());
        this._updateCursor();
        this._updateTimers();

        this._root.remove_all_transitions();
        this._root.show();
        this._root.ease({
            opacity: 255,
            duration: FADE_IN_MS,
            mode: Clutter.AnimationMode.EASE_OUT_QUAD,
        });
    }

    _hide() {
        this._stopTracking();
        this._root.remove_all_transitions();
        this._root.ease({
            opacity: 0,
            duration: FADE_OUT_MS,
            mode: Clutter.AnimationMode.EASE_OUT_QUAD,
            onComplete: () => {
                if (!this._visible)
                    this._root?.hide();
            },
        });
    }

    _stopTracking() {
        if (this._positionChangedId) {
            this._cursorTracker.disconnect(this._positionChangedId);
            this._positionChangedId = 0;
        }
        if (this._laterId) {
            global.compositor.get_laters().remove(this._laterId);
            this._laterId = 0;
        }
        this._stopTimers();
        this._setCursorInhibited(false);
    }

    // ---------------------------------------------------------------------------------------------
    _queuePositionUpdate() {
        if (this._laterId)
            return;
        this._laterId = global.compositor.get_laters().add(Meta.LaterType.BEFORE_REDRAW, () => {
            this._laterId = 0;
            this._updatePosition();
            return GLib.SOURCE_REMOVE;
        });
    }

    _monitorAt(x, y) {
        const monitors = Main.layoutManager.monitors;
        const index = monitors.findIndex(m =>
            x >= m.x && x < m.x + m.width && y >= m.y && y < m.y + m.height);
        return index >= 0 ? index : Main.layoutManager.primaryIndex;
    }

    _updatePosition() {
        const [coords] = this._cursorTracker.get_pointer();
        const [x, y] = [coords.x, coords.y];
        this._pointer = [x, y];

        const index = this._monitorAt(x, y);
        if (index !== this._monitorIndex) {
            this._monitorIndex = index;
            this._trailPoints = [];
            this._layoutMonitors();
        }

        const monitor = Main.layoutManager.monitors[this._monitorIndex];
        if (!monitor)
            return;

        // Pointer position relative to the monitor, snapped to device pixels
        const scale = this._monitorGroup.get_resource_scale() || 1;
        const snap = v => Math.round(v * scale) / scale;
        const lx = snap(x - monitor.x);
        const ly = snap(y - monitor.y);
        const c = this._canvasSize;
        const sx = snap(lx - c / 2);
        const sy = snap(ly - c / 2);

        this._spot.set_position(sx, sy);
        this._uiClone.set_position(-(monitor.x + sx), -(monitor.y + sy));

        // Shade around the spot square
        const [mw, mh] = [monitor.width, monitor.height];
        const [top, bottom, left, right] = this._shadeRects;
        top.set_position(0, 0);
        top.set_size(mw, Math.max(0, sy));
        bottom.set_position(0, sy + c);
        bottom.set_size(mw, Math.max(0, mh - (sy + c)));
        left.set_position(0, sy);
        left.set_size(Math.max(0, sx), c);
        right.set_position(sx + c, sy);
        right.set_size(Math.max(0, mw - (sx + c)), c);

        // Laser dot
        const dotSize = this._settings.get_int('dot-size');
        this._solidDot.set_position(lx - dotSize / 2, ly - dotSize / 2);
        const diffuseSize = this._diffuseSize;
        this._diffuseDot.set_position(lx - diffuseSize / 2, ly - diffuseSize / 2);

        // Cursor replacement (crosshair: centered, pointer arrow: hotspot top left)
        if (this._settings.get_string('cursor') === 'crosshair')
            this._cursorArea.set_position(lx - CURSOR_SIZE / 2, ly - CURSOR_SIZE / 2);
        else
            this._cursorArea.set_position(lx, ly);

        this._currentDot = [lx, ly];
        if (this._trailPoints.length === 0)
            this._resetTrail();
        this._updateTrail();
    }

    _layoutMonitors() {
        const monitors = Main.layoutManager.monitors;
        const monitor = monitors[this._monitorIndex];
        if (!monitor)
            return;

        this._monitorGroup.set_position(monitor.x, monitor.y);
        this._monitorGroup.set_size(monitor.width, monitor.height);

        for (const shade of this._otherMonitorShades)
            shade.destroy();
        this._otherMonitorShades = [];

        if (this._settings.get_boolean('multi-screen-overlay') &&
            this._settings.get_boolean('show-spot-shade')) {
            monitors.forEach((m, i) => {
                if (i === this._monitorIndex)
                    return;
                const shade = new St.Widget({x: m.x, y: m.y, width: m.width, height: m.height,
                    style: `background-color: ${this._shadeCss};`});
                this._root.insert_child_below(shade, this._monitorGroup);
                this._otherMonitorShades.push(shade);
            });
        }

        this._applySpotSize();
    }

    // ---------------------------------------------------------------------------------------------
    _applySettings() {
        const s = this._settings;
        this._shape = shapeFromSettings(s);

        const showShade = s.get_boolean('show-spot-shade');
        this._shadeColor = parseColor(s.get_string('shade-color'));
        this._shadeOpacity = s.get_double('shade-opacity');
        this._shadeCss = cssColor(this._shadeColor, this._shadeOpacity);
        for (const rect of this._shadeRects) {
            rect.visible = showShade;
            rect.style = `background-color: ${this._shadeCss};`;
        }

        // Laser dot
        const showDot = s.get_boolean('show-center-dot');
        const dotMode = s.get_string('dot-mode');
        const dotSize = s.get_int('dot-size');
        const dotColor = parseColor(s.get_string('dot-color'));
        const dotOpacity = s.get_double('dot-opacity');
        this._solidDot.visible = showDot && dotMode === 'solid';
        this._solidDot.set_size(dotSize, dotSize);
        this._solidDot.style = `background-color: ${cssColor(dotColor, 1)}; ` +
            `border-radius: ${dotSize / 2}px;`;
        this._solidDot.opacity = Math.round(dotOpacity * 255);

        this._diffuseSize = Math.max(24, dotSize * 5);
        this._diffuseDot.visible = showDot && dotMode === 'diffuse';
        this._diffuseDot.set_size(this._diffuseSize, this._diffuseSize);
        this._diffuseDot.opacity = Math.round(dotOpacity * 255);
        this._diffuseEffect.update({
            outputSize: [this._diffuseSize, this._diffuseSize],
            dotSize,
            color: [...dotColor, 1],
            time: 0,
        });

        this._trail.visible = showDot && s.get_boolean('dot-trail-enabled');
        this._trail.opacity = Math.round(dotOpacity * 255);
        this._dotColor = dotColor;

        // Cursor replacement drawing
        const cursor = s.get_string('cursor');
        this._cursorArea.visible = cursor === 'crosshair' || cursor === 'pointer';
        this._cursorArea.queue_repaint();

        this._monitorIndex = -1; // re-layout (multi-screen shade, spot size)
        if (this._visible) {
            this._updatePosition();
            this._updateCursor();
            this._updateTimers();
        } else {
            this._applySpotSize();
        }
    }

    _applySpotSize() {
        const monitor = Main.layoutManager.monitors[this._monitorIndex] ??
            Main.layoutManager.primaryMonitor;
        if (!monitor)
            return;

        const relative = monitor.height / 100 * this._settings.get_int('spot-size');
        this._spotSize = Math.round(Math.max(MIN_SPOT_SIZE, Math.min(relative, monitor.height)));

        // Rotated shapes need room for their corners
        const rotated = (this._shape.rotation % 360) !== 0;
        this._canvasSize = rotated ? Math.ceil(this._spotSize * Math.SQRT2) : this._spotSize;
        const c = this._canvasSize;

        this._spot.set_size(c, c);
        this._canvas.set_size(c, c);
        this._canvas.queue_repaint();

        this._zoomGroup.set_size(c, c);
        this._zoomGroup.visible = this._settings.get_boolean('zoom-enabled');
        const scale = this._zoomGroup.get_resource_scale() || 1;
        this._zoomEffect.update({
            zoom: this._settings.get_double('zoom-factor'),
            mode: this._settings.get_string('zoom-mode'),
            sizePx: [c * scale, c * scale],
            radiusPx: this._spotSize / 2 * scale,
            shape: this._shape,
        });
    }

    // ---------------------------------------------------------------------------------------------
    _paintSpot(area) {
        const cr = area.get_context();
        const c = this._canvasSize;
        const r = this._spotSize / 2;
        const s = this._settings;

        cr.setOperator(Cairo.Operator.CLEAR);
        cr.paint();
        cr.setOperator(Cairo.Operator.OVER);
        cr.setFillRule(Cairo.FillRule.EVEN_ODD);

        if (s.get_boolean('show-spot-shade')) {
            cr.rectangle(0, 0, c, c);
            appendShapePath(cr, this._shape, c / 2, c / 2, r);
            cr.setSourceRGBA(...this._shadeColor, this._shadeOpacity);
            cr.fill();
        }

        const borderSize = s.get_int('border-size');
        if (s.get_boolean('show-border') && borderSize > 0) {
            appendShapePath(cr, this._shape, c / 2, c / 2, r);
            appendShapePath(cr, this._shape, c / 2, c / 2, r * (100 - borderSize) / 100);
            cr.setSourceRGBA(...parseColor(s.get_string('border-color')),
                s.get_double('border-opacity'));
            cr.fill();
        }

        cr.$dispose();
    }

    _paintCursor(area) {
        const cr = area.get_context();
        cr.setOperator(Cairo.Operator.CLEAR);
        cr.paint();
        cr.setOperator(Cairo.Operator.OVER);

        const half = CURSOR_SIZE / 2;
        if (this._settings.get_string('cursor') === 'crosshair') {
            cr.setLineWidth(3);
            cr.setSourceRGBA(0, 0, 0, 0.8);
            cr.moveTo(half, 2);
            cr.lineTo(half, CURSOR_SIZE - 2);
            cr.moveTo(2, half);
            cr.lineTo(CURSOR_SIZE - 2, half);
            cr.stroke();
            cr.setLineWidth(1);
            cr.setSourceRGBA(1, 1, 1, 1);
            cr.moveTo(half, 3);
            cr.lineTo(half, CURSOR_SIZE - 3);
            cr.moveTo(3, half);
            cr.lineTo(CURSOR_SIZE - 3, half);
            cr.stroke();
        } else {
            // Arrow pointer, hotspot top left
            cr.moveTo(1, 1);
            cr.lineTo(1, 22);
            cr.lineTo(6.5, 16.5);
            cr.lineTo(10.5, 25);
            cr.lineTo(14, 23.5);
            cr.lineTo(10, 15.5);
            cr.lineTo(17, 15.5);
            cr.closePath();
            cr.setSourceRGBA(1, 1, 1, 1);
            cr.fillPreserve();
            cr.setLineWidth(1.2);
            cr.setSourceRGBA(0, 0, 0, 1);
            cr.stroke();
        }
        cr.$dispose();
    }

    // ---------------------------------------------------------------------------------------------
    _updateCursor() {
        // Any cursor setting other than 'default' hides the real cursor while the spotlight is
        // shown; 'crosshair' and 'pointer' draw their own replacement.
        this._setCursorInhibited(this._visible && this._settings.get_string('cursor') !== 'default');
    }

    _setCursorInhibited(inhibit) {
        if (inhibit === this._cursorInhibited)
            return;
        this._cursorInhibited = inhibit;
        if (inhibit)
            this._cursorTracker.inhibit_cursor_visibility();
        else
            this._cursorTracker.uninhibit_cursor_visibility();
    }

    // ---------------------------------------------------------------------------------------------
    _stopTimers() {
        for (const id of this._timers)
            GLib.source_remove(id);
        this._timers = [];
    }

    _updateTimers() {
        this._stopTimers();
        if (!this._visible)
            return;

        if (this._diffuseDot.visible) {
            this._timers.push(GLib.timeout_add(GLib.PRIORITY_DEFAULT, DOT_ANIMATION_INTERVAL_MS, () => {
                this._diffuseEffect.setTime((GLib.get_monotonic_time() / 1e6) % 100);
                return GLib.SOURCE_CONTINUE;
            }));
        }

        if (this._trail.visible) {
            this._resetTrail();
            this._timers.push(GLib.timeout_add(GLib.PRIORITY_DEFAULT, TRAIL_INTERVAL_MS, () => {
                this._advanceTrail();
                return GLib.SOURCE_CONTINUE;
            }));
        }
    }

    _resetTrail() {
        const current = this._currentDot ?? [0, 0];
        this._trailPoints = Array.from({length: TRAIL_POINTS - 1}, () => [...current]);
    }

    _advanceTrail() {
        const current = this._currentDot;
        if (!current)
            return;
        const [dx, dy] = [current[0] - this._trailPoints[0][0], current[1] - this._trailPoints[0][1]];
        if (dx * dx + dy * dy > TRAIL_RESET_DISTANCE_SQUARED) {
            this._resetTrail();
        } else {
            this._trailPoints.pop();
            this._trailPoints.unshift([...current]);
        }
        this._updateTrail();
    }

    _updateTrail() {
        if (!this._trail.visible || !this._currentDot)
            return;

        const points = [this._currentDot, ...this._trailPoints];
        const dotSize = this._settings.get_int('dot-size');
        const margin = Math.max(4, dotSize);
        const xs = points.map(p => p[0]);
        const ys = points.map(p => p[1]);
        const [minX, minY] = [Math.min(...xs) - margin, Math.min(...ys) - margin];
        const width = Math.max(1, Math.max(...xs) - Math.min(...xs) + margin * 2);
        const height = Math.max(1, Math.max(...ys) - Math.min(...ys) + margin * 2);

        this._trail.set_position(minX, minY);
        this._trail.set_size(width, height);
        this._trailEffect.update({
            outputSize: [width, height],
            dotSize,
            color: [...this._dotColor, 1],
            points: points.map(([x, y]) => [x - minX, y - minY]),
        });
    }
}
