package com.spesengine.cube;

import org.libsdl.app.SDLActivity;

/**
 * Entry point for the Spes Engine Android cube sample.
 *
 * SDLActivity's default library list ends with "main"; ours ends with "spes_cube" so that the
 * SDL_main symbol exported by samples/cube/main.cpp is called on SDL's native thread.
 */
public class MainActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL3", "spes_cube" };
    }
}
