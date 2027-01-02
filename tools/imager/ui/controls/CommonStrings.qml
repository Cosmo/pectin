/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (C) 2025 Raspberry Pi Ltd
 * Modified for Pectin Imager. Only the button name helper is used.
 */
pragma Singleton
import QtQuick
QtObject {
    function controlAccessibleName(name, description, enabled) {
        if (!enabled && description !== "") return name + ", " + description + " (disabled)"
        if (!enabled)                       return name + " (disabled)"
        if (description !== "")             return name + ", " + description
        return name
    }
}
