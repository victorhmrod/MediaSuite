/*
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Reduced from LibreOffice 26.2.7.3, android/Bootstrap. Package, class and method names are the ones the
 * native library looks for.
 */
package org.libreoffice.kit;

import android.content.res.AssetManager;

import java.nio.ByteBuffer;

public final class LibreOfficeKit {
    private LibreOfficeKit() {}

    private static AssetManager assets;  // the native side keeps using it

    private static native boolean initializeNative(String dataDir, String cacheDir, String apkFile, AssetManager mgr);
    private static native ByteBuffer getLibreOfficeKitHandle();

    /** dataDir holds what the package has under assets/unpack. */
    public static Office start(String dataDir, String cacheDir, String apkFile, AssetManager manager) {
        for (String library : new String[] {"nspr4", "plds4", "plc4", "nssutil3", "freebl3", "sqlite3", "softokn3", "nss3", "nssckbi",
                                            "nssdbm3", "smime3", "ssl3", "c++_shared", "lo-native-code"}) System.loadLibrary(library);
        assets = manager;
        return initializeNative(dataDir, cacheDir, apkFile, manager) ? new Office(getLibreOfficeKitHandle()) : null;
    }
}
