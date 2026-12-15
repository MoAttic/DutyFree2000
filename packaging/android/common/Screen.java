// SPDX-License-Identifier: GPL-3.0-or-later
package org.dutyfree2000.ui;

import android.app.Activity;
import android.view.*;
import android.widget.*;

public final class Screen extends LinearLayout {
    public Screen(Activity activity) {
        super(activity);
        ScrollView scroll = new ScrollView(activity);
        int pad = Math.round(20 * getResources().getDisplayMetrics().density);
        setOrientation(VERTICAL);
        setPadding(pad, pad, pad, pad);
        scroll.addView(this);
        scroll.setOnApplyWindowInsetsListener((view, insets) -> {
            view.setPadding(insets.getSystemWindowInsetLeft(), insets.getSystemWindowInsetTop(),
                            insets.getSystemWindowInsetRight(), insets.getSystemWindowInsetBottom());
            return insets;
        });
        activity.setContentView(scroll);
    }

    public TextView text(String content, int size) {
        TextView label = new TextView(getContext());
        label.setTextSize(size);
        label.setText(content);
        label.setPadding(0, 12, 0, 12);
        addView(label);
        return label;
    }

    public Button button(String title, OnClickListener action) {
        Button button = new Button(getContext());
        button.setText(title);
        button.setAllCaps(false);
        button.setOnClickListener(action);
        addView(button);
        return button;
    }

    public ProgressBar progress() {
        ProgressBar bar = new ProgressBar(getContext(), null, android.R.attr.progressBarStyleHorizontal);
        addView(bar);
        return bar;
    }
}
