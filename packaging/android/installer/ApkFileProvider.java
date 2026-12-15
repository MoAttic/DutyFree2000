// SPDX-License-Identifier: GPL-3.0-or-later
package org.dutyfree2000.installer;

import android.content.*;
import android.database.*;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import java.io.*;

public final class ApkFileProvider extends ContentProvider {
    static final String NAME = "DutyFree2000.apk";
    static final Uri URI = Uri.parse("content://org.dutyfree2000.installer.provider/" + NAME);
    static final String MIME = "application/vnd.android.package-archive";

    public boolean onCreate() { return true; }
    public String getType(Uri uri) { return URI.equals(uri) ? MIME : null; }

    public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        if (!URI.equals(uri) || !"r".equals(mode)) throw new FileNotFoundException("Invalid APK request");
        return ParcelFileDescriptor.open(new File(getContext().getFilesDir(), NAME),
                                         ParcelFileDescriptor.MODE_READ_ONLY);
    }

    public Cursor query(Uri uri, String[] columns, String selection, String[] args, String sort) {
        if (!URI.equals(uri)) return null;
        if (columns == null) columns = new String[]{OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE};
        MatrixCursor cursor = new MatrixCursor(columns);
        MatrixCursor.RowBuilder row = cursor.newRow();
        for (String column : columns) {
            if (OpenableColumns.DISPLAY_NAME.equals(column)) row.add(NAME);
            else if (OpenableColumns.SIZE.equals(column)) row.add(new File(getContext().getFilesDir(), NAME).length());
            else row.add(null);
        }
        return cursor;
    }

    public Uri insert(Uri uri, ContentValues values) { throw new UnsupportedOperationException(); }
    public int delete(Uri uri, String where, String[] args) { throw new UnsupportedOperationException(); }
    public int update(Uri uri, ContentValues values, String where, String[] args) {
        throw new UnsupportedOperationException();
    }
}
