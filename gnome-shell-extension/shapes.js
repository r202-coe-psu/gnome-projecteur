// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
//
// Spotlight shape geometry, shared by the cairo drawing (shade, border) and the zoom shader.
// Ported from Projecteur's former QML shapes (Circle, Square, Star, Ngon).

export const SHAPE_IDS = {circle: 0, square: 1, star: 2, ngon: 3};

/**
 * Shape parameters from the settings.
 *
 * @param {Gio.Settings} settings - org.projecteur.Projecteur settings
 * @returns {object} shape description
 */
export function shapeFromSettings(settings) {
    const name = settings.get_string('spot-shape');
    const rotationAllowed = name !== 'circle';
    return {
        name,
        id: SHAPE_IDS[name] ?? 0,
        rotation: rotationAllowed ? settings.get_double('spot-rotation') : 0,
        squareRadius: settings.get_int('shape-square-radius') / 100,
        starPoints: settings.get_int('shape-star-points'),
        starInnerRadius: settings.get_int('shape-star-inner-radius') / 100,
        ngonSides: settings.get_int('shape-ngon-sides'),
    };
}

/**
 * The polygon of a star or regular polygon, vertices relative to the center.
 * The first vertex points up, like the former QML shapes.
 *
 * @param {object} shape - shape description
 * @param {number} r - outer radius
 * @returns {Array<number[]>} vertices
 */
function polygon(shape, r) {
    const vertices = [];
    const start = -Math.PI / 2;
    if (shape.name === 'star') {
        const n = Math.max(3, shape.starPoints);
        const delta = 2 * Math.PI / n;
        // Maximum inner distance: the inner vertex on the line between two outer points
        const innerDistance = r * Math.cos(Math.PI / n) * shape.starInnerRadius;
        for (let i = 0; i < n; i++) {
            const outer = start + i * delta;
            const inner = outer + delta / 2;
            vertices.push([r * Math.cos(outer), r * Math.sin(outer)]);
            vertices.push([innerDistance * Math.cos(inner), innerDistance * Math.sin(inner)]);
        }
    } else {
        const n = Math.max(3, shape.ngonSides);
        const delta = 2 * Math.PI / n;
        for (let i = 0; i < n; i++)
            vertices.push([r * Math.cos(start + i * delta), r * Math.sin(start + i * delta)]);
    }
    return vertices;
}

/**
 * Add the shape outline to the current cairo path.
 *
 * @param {Cairo.Context} cr - cairo context
 * @param {object} shape - shape description
 * @param {number} cx - center x
 * @param {number} cy - center y
 * @param {number} r - half the spot size
 */
export function appendShapePath(cr, shape, cx, cy, r) {
    cr.save();
    cr.translate(cx, cy);
    cr.rotate(shape.rotation * Math.PI / 180);

    switch (shape.name) {
    case 'square': {
        const radius = Math.min(r, r * shape.squareRadius);
        cr.newSubPath();
        cr.arc(r - radius, -r + radius, radius, -Math.PI / 2, 0);
        cr.arc(r - radius, r - radius, radius, 0, Math.PI / 2);
        cr.arc(-r + radius, r - radius, radius, Math.PI / 2, Math.PI);
        cr.arc(-r + radius, -r + radius, radius, Math.PI, 1.5 * Math.PI);
        cr.closePath();
        break;
    }
    case 'star':
    case 'ngon': {
        const vertices = polygon(shape, r);
        cr.moveTo(...vertices[0]);
        for (const v of vertices.slice(1))
            cr.lineTo(...v);
        cr.closePath();
        break;
    }
    default:
        cr.newSubPath();
        cr.arc(0, 0, r, 0, 2 * Math.PI);
        cr.closePath();
    }
    cr.restore();
}
