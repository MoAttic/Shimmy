// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.util.Log;
import android.view.Gravity;
import android.widget.FrameLayout;
import android.widget.ProgressBar;

import java.io.IOException;
import java.io.InputStream;

/**
 * Opens the system file picker and copies the picked file to a path under filesDir with
 * {@link ShimmyPickCopy}. The game starts it and polls it through {@code shimmy/pick_file.h}.
 */
public class ShimmyPickFileActivity extends Activity {
    private static final String TAG = "ShimmyPickFile";
    private static final String DESTINATION = "io.shimmy.installer.DESTINATION";
    private static final int PICK_REQUEST = 1;

    // The numbers of ShimmyPickFileState in shimmy/pick_file.h.
    private static final int IDLE = 0;
    private static final int PENDING = 1;
    private static final int COPIED = 2;
    private static final int CANCELLED = 3;
    private static final int FAILED = 4;

    private static volatile int state = IDLE;
    private static volatile boolean copying;
    /** The Activity on screen for this pick, which a finished copy closes. UI thread only. */
    private static ShimmyPickFileActivity current;

    /** Starts a pick, or answers false while one is pending. Called from native code on any thread. */
    static synchronized boolean open(Activity from, String destination) {
        if (state == PENDING) {
            return false;
        }
        from.startActivity(new Intent(from, ShimmyPickFileActivity.class).putExtra(DESTINATION, destination));
        state = PENDING;
        return true;
    }

    /** Where the last pick stands. Called from native code on any thread. */
    static int state() {
        return state;
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        current = this;
        if (savedInstanceState != null) {
            // The picker is open above this Activity or the copy runs. IDLE means Android ended the
            // process meanwhile, and the result still arrives here.
            if (state == IDLE) {
                state = PENDING;
            } else if (state != PENDING) {
                finish();
            }
            return;
        }
        state = PENDING;
        Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT)
            .addCategory(Intent.CATEGORY_OPENABLE)
            .setType("*/*");
        try {
            startActivityForResult(pick, PICK_REQUEST);
        } catch (ActivityNotFoundException e) {
            Log.e(TAG, "No file picker", e);
            end(FAILED);
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        Uri uri = data == null ? null : data.getData();
        if (resultCode != RESULT_OK || uri == null) {
            end(CANCELLED);
            return;
        }
        FrameLayout layout = new FrameLayout(this);
        layout.addView(new ProgressBar(this), new FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.CENTER));
        setContentView(layout);
        copying = true;
        String destination = getIntent().getStringExtra(DESTINATION);
        new Thread(() -> {
            int result = FAILED;
            try (InputStream in = getContentResolver().openInputStream(uri)) {
                if (in == null) {
                    throw new IOException("The picker gave no stream");
                }
                ShimmyPickCopy.copy(in, getFilesDir(), destination);
                result = COPIED;
            } catch (IOException | SecurityException e) {
                Log.e(TAG, "Cannot copy the picked file", e);
            }
            state = result;
            copying = false;
            runOnUiThread(() -> {
                if (current != null) {
                    current.finish();
                }
            });
        }, "Picked file copy").start();
    }

    @Override
    protected void onDestroy() {
        // Android can clear this Activity with no result, as when the launcher reopens the game.
        if (isFinishing() && state == PENDING && !copying) {
            state = CANCELLED;
        }
        if (current == this) {
            current = null;
        }
        super.onDestroy();
    }

    private void end(int result) {
        state = result;
        finish();
    }
}
