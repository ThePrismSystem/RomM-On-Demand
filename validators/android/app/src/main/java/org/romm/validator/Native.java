package org.romm.validator;
final class Native {
 static { System.loadLibrary("validator"); }
 static native String init(byte[] root, byte[] trustedPem);
 static native byte[] json(int kind);
 static native void connect(byte[] server,byte[] user,byte[] password,boolean http,int cache);
 static native int checkCatalog(MainActivity reportTarget);
 static native int checkFile(long id,MainActivity reportTarget);
 static native void disconnect();
}
