package org.romm.validator;
final class Native {
 static { System.loadLibrary("validator"); }
 static native String init(byte[] root, byte[] trustedPem);
 static native byte[] json(int kind);
 static native void connect(byte[] server,byte[] user,byte[] password,boolean http,int cache);
 static native void disconnect();
 static native long open(long id);
 static native byte[] read(long handle,long offset,int length);
 static native void close(long handle);
}
