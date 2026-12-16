// SPDX-License-Identifier: GPL-3.0-or-later
#include "installer_version.h"
#include <shimmy/shimmy.h>

extern "C" ShimmyVersionSummary df_compare_versions(const char *installed, const char *target) {
    if (!installed || !target || installer::fields(installed).empty() || installer::fields(target).empty())
        return shimmy_compare_versions(installed, target);
    int order = installer::compare(installed, target);
    if (order < 0) return {SHIMMY_VER_UPGRADE, SHIMMY_TONE_POSITIVE, "Upgrade"};
    if (order > 0) return {SHIMMY_VER_DOWNGRADE, SHIMMY_TONE_WARNING, "Downgrade"};
    return {SHIMMY_VER_SAME, SHIMMY_TONE_NEUTRAL, "Reinstall same version"};
}
