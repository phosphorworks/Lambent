// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import Phosphor.Design as Design
import Phosphor.Theme
import QtQuick

// The bindings between the appearance store and Phosphor.Design. The shell and
// each preview that stands in for it (scripts/nested-shell) hold one, so a
// Phosphor.Design surface and a shell surface show the same colors, focus,
// motion and metrics everywhere.
Item {
    // Sync reduced motion and design tokens into both Phosphor.Theme and
    // Phosphor.Design so every surface follows the persisted appearance store.
    Binding {
        target: Motion
        property: "reducedMotion"
        value: ShellMotion.reducedMotion || !Appearance.settings.motion
    }
    Binding {
        target: Design.Motion
        property: "reduced"
        value: ShellMotion.reducedMotion || !Appearance.settings.motion
    }
    Binding {
        target: Design.Theme
        property: "scheme"
        value: Appearance.light ? "light" : "dark"
    }
    Binding {
        target: Design.Theme
        property: "glow"
        value: Appearance.glow
    }
    Binding {
        target: Design.Theme
        property: "material"
        value: Appearance.glass ? "glass" : "solid"
    }
    // One source of color: the roles of the appearance. Every Phosphor.Design
    // surface retints with the shell's own colors, and the shell's focus
    // choice (-1 follows the theme) picks the focus color.
    Binding {
        target: Design.Theme
        property: "palette"
        value: AppearanceStore.roles
    }
    Binding {
        target: Design.Theme
        property: "focusStop"
        value: Appearance.settings.focusStop
    }
    Binding {
        target: Design.Theme
        property: "backdropLuminance"
        value: AppearanceStore.backdropLuminance
    }
    // One glass: the Phosphor.Design surfaces take the opacity of the shell.
    Binding {
        target: Design.Theme
        property: "glassOpacity"
        value: Appearance.surfaceOpacity
    }
    // The status colors, the focus and the drop target of the shell are
    // Design.Theme's: harmonized with the palette and checked for contrast.
    // The focus follows the focus choice of the shell.
    Binding {
        target: Appearance
        property: "focus"
        value: Design.Theme.focus
    }
    Binding {
        target: Appearance
        property: "target"
        value: Design.Theme.target
    }
    Binding {
        target: Appearance
        property: "danger"
        value: Design.Theme.danger
    }
    Binding {
        target: Appearance
        property: "success"
        value: Design.Theme.success
    }
    Binding {
        target: Appearance
        property: "warning"
        value: Design.Theme.warning
    }
    Binding {
        target: Design.Metrics
        property: "corners"
        value: Appearance.radius
    }
    Binding {
        target: Design.Metrics
        property: "density"
        value: Appearance.compact ? "compact" : "comfortable"
    }
    Binding {
        target: Design.Metrics
        property: "spread"
        value: Appearance.gap
    }
}
