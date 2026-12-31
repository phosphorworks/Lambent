// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import Phosphor.Design

// What Lambent adds to a page of another module: its sections in one column. The host gives `domain`, which has the
// values. For its rows, it has what LambentPage has. The anchors go to the page around it, with the name of
// this module before them, as the search asks for them.
Column {
    id: root

    required property QtObject domain
    readonly property QtObject controller: domain
    // The item of each anchor. When the computer gets or loses its battery, the new rows register all the anchors again.
    property var _items: ({})
    property Item _registry: null

    function registerSearchAnchor(anchorId: string, item: Item): void {
        _items[anchorId] = item;
        Qt.callLater(root._tellPage);
    }
    // The sections have their place in the page after their rows are complete.
    function _tellPage(): void {
        for (let place = parent; place && !_registry; place = place.parent) {
            if (typeof place.registerSearchAnchor === "function")
                _registry = place;
        }
        if (_registry)
            Object.keys(_items).forEach(anchorId => _registry.registerSearchAnchor("lambent:" + anchorId, _items[anchorId]));
    }

    spacing: Metrics.gapSection
    // A page that closes too gets no call: its functions do not work any more.
    Component.onDestruction: {
        if (_registry && !_registry.searchAnchorsClosed)
            Object.keys(_items).forEach(anchorId => _registry.unregisterSearchAnchor("lambent:" + anchorId, _items[anchorId]));
    }
}
