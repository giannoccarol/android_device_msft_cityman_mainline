/*
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.oneplus2.keyhandler;

import android.app.NotificationManager;
import android.content.Context;
import android.media.AudioManager;
import android.provider.Settings;
import android.view.KeyEvent;

import com.android.internal.os.DeviceKeyHandler;

/**
 * The alert slider. The kernel reports its position as a key press of one of
 * three scan codes, on every move and once when the device is opened.
 */
public class KeyHandler implements DeviceKeyHandler {
    private static final String TAG = "OnePlus2KeyHandler";

    private static final int POSITION_TOP = 601;
    private static final int POSITION_MIDDLE = 602;
    private static final int POSITION_BOTTOM = 603;

    private final AudioManager mAudioManager;
    private final NotificationManager mNotificationManager;

    public KeyHandler(Context context) {
        mAudioManager = context.getSystemService(AudioManager.class);
        mNotificationManager = context.getSystemService(NotificationManager.class);
    }

    @Override
    public KeyEvent handleKeyEvent(KeyEvent event) {
        int scanCode = event.getScanCode();
        if (scanCode < POSITION_TOP || scanCode > POSITION_BOTTOM) {
            return event;
        }
        if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) {
            setPosition(scanCode);
        }
        return null;
    }

    private void setPosition(int position) {
        switch (position) {
            case POSITION_TOP:
                setZenMode(Settings.Global.ZEN_MODE_OFF);
                mAudioManager.setRingerModeInternal(AudioManager.RINGER_MODE_SILENT);
                break;
            case POSITION_MIDDLE:
                mAudioManager.setRingerModeInternal(AudioManager.RINGER_MODE_NORMAL);
                setZenMode(Settings.Global.ZEN_MODE_IMPORTANT_INTERRUPTIONS);
                break;
            case POSITION_BOTTOM:
                mAudioManager.setRingerModeInternal(AudioManager.RINGER_MODE_NORMAL);
                setZenMode(Settings.Global.ZEN_MODE_OFF);
                break;
        }
    }

    private void setZenMode(int mode) {
        if (mNotificationManager.getZenMode() != mode) {
            mNotificationManager.setZenMode(mode, null, TAG, true);
        }
    }
}
