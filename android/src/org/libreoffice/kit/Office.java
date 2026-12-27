/*
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Reduced from LibreOffice 26.2.7.3, android/Bootstrap.
 */
package org.libreoffice.kit;

import java.nio.ByteBuffer;

public class Office {
    private final ByteBuffer handle;  // read by the native side

    Office(ByteBuffer handle) {
        this.handle = handle;
    }

    public native String getError();
    private native ByteBuffer documentLoadNative(String url);

    /** Null when the document cannot be opened; getError() has the reason. */
    public Document documentLoad(String url) {
        ByteBuffer document = documentLoadNative(url);
        return document == null ? null : new Document(document);
    }
}
