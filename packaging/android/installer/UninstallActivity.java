// SPDX-License-Identifier: GPL-3.0-or-later
package org.dutyfree2000.installer;

import io.shimmy.installer.ShimmyAndroidConfig;
import io.shimmy.installer.ShimmyUninstallActivity;

public final class UninstallActivity extends ShimmyUninstallActivity {
    @Override protected ShimmyAndroidConfig createShimmyConfig() {
        return SetupActivity.buildShimmyConfig(this);
    }
}
