package org.pathofbuilding.mobile;

import org.libsdl.app.SDLActivity;

/** Runs the native Path of Building host (libmain.so) through SDL. */
public class PoBActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL2", "main" };
    }
}
