/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.oneplus2parts;

import android.content.SharedPreferences;
import android.media.AudioManager;
import android.os.Bundle;

import androidx.preference.Preference;
import androidx.preference.PreferenceFragmentCompat;
import androidx.preference.PreferenceManager;

/**
 * Stereo speakers: the audio HAL plays one channel on the earpiece and the
 * other on the loudspeaker, and keeps the setting across reboots. The
 * settings reach it as audio parameters.
 */
public class StereoSpeakerFragment extends PreferenceFragmentCompat
        implements Preference.OnPreferenceChangeListener {

    private static final String KEY_ENABLED = "stereo_speaker_enabled";
    private static final String KEY_GAIN = "stereo_speaker_gain";
    private static final String DEFAULT_GAIN = "12";

    @Override
    public void onCreatePreferences(Bundle savedInstanceState, String rootKey) {
        setPreferencesFromResource(R.xml.stereo_speaker_settings, rootKey);
        findPreference(KEY_ENABLED).setOnPreferenceChangeListener(this);
        findPreference(KEY_GAIN).setOnPreferenceChangeListener(this);
    }

    @Override
    public boolean onPreferenceChange(Preference preference, Object newValue) {
        SharedPreferences prefs = PreferenceManager.getDefaultSharedPreferences(requireContext());
        boolean enabled = KEY_ENABLED.equals(preference.getKey())
                ? (Boolean) newValue : prefs.getBoolean(KEY_ENABLED, false);
        String gain = KEY_GAIN.equals(preference.getKey())
                ? (String) newValue : prefs.getString(KEY_GAIN, DEFAULT_GAIN);
        requireContext().getSystemService(AudioManager.class).setParameters(
                "stereo_speaker=" + (enabled ? "on" : "off") + ";stereo_speaker_gain=" + gain);
        return true;
    }
}
