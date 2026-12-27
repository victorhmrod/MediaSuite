/*
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Reduced from LibreOffice 26.2.7.3, android/Bootstrap.
 */
package org.libreoffice.kit;

import java.nio.ByteBuffer;

public class Document {
    private final ByteBuffer handle;  // read by the native side

    Document(ByteBuffer handle) {
        this.handle = handle;
    }

    public native void destroy();
    /** The format is a file extension. Zero means failure; Office.getError() has the reason. */
    public native int saveAs(String url, String format, String options);
}
