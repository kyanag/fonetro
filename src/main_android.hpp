#pragma once

// Android SAF import bridge (T2.2). Only compiled for the Android shared
// library; desktop builds keep all import/scan logic inside GameLibrary.

namespace fonetro {

// Asks FonetroActivity to launch the system file picker (ACTION_OPEN_DOCUMENT).
// Returns false when the JNI bridge is unavailable.
bool android_request_game_import();

// Called from the Kotlin SAF callback (native thread may differ from the UI
// thread): records how many files were copied into files/imported/<hash>/<name>.
void android_report_imported(int count);

// Consumes and clears the pending imported-file count on the UI thread.
int android_take_imported_count();

// Soft keyboard (IME) height in window pixels, reported by FonetroActivity's
// WindowInsets listener and consumed by the UI thread to lift bottom bars above
// the keyboard. 0 when the keyboard is hidden.
void android_report_ime_inset(int bottom_px);
int android_ime_inset_px();

} // namespace fonetro
