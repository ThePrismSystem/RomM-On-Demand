package org.romm.validator;

import android.app.*;
import android.os.*;
import android.content.*;
import android.graphics.Color;
import android.view.*;
import android.widget.*;
import android.text.*;
import org.json.*;
import java.util.*;
import java.util.concurrent.*;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.io.File;

public class MainActivity extends Activity {
 final ExecutorService worker=Executors.newSingleThreadExecutor();
 final int block=1048576;
 LinearLayout body, connection, library;
 EditText server,user,password,search;
 Spinner cache,platform;
 TextView status,results,selection;
 Button connect,disconnect,choose,cartridge,disc,export,save;
 CheckBox http;
 JSONArray files=new JSONArray(), rows=new JSONArray();
 JSONObject selected;
 String version="unknown", initial="Not tested", connected="Not tested", statistics="";
 boolean busy=false, online=false;
 int capacity=64;
 static byte[] utf(String s){return s.getBytes(StandardCharsets.UTF_8);}
 static String decode(byte[] b){return new String(b,StandardCharsets.UTF_8);}
 TextView label(String s){TextView t=new TextView(this);t.setText(s);t.setPadding(8,8,8,8);body.addView(t);return t;}
 Button button(String s,Runnable r){Button b=new Button(this);b.setText(s);b.setOnClickListener(v->r.run());body.addView(b);return b;}
 EditText input(String hint,boolean secret){EditText e=new EditText(this);e.setHint(hint);e.setSingleLine(true);if(secret)e.setInputType(129);body.addView(e);return e;}
 Spinner spinner(String[] values){Spinner s=new Spinner(this);s.setAdapter(new ArrayAdapter<String>(this,android.R.layout.simple_spinner_dropdown_item,values));body.addView(s);return s;}
 @Override public void onCreate(Bundle b){
  super.onCreate(b);
  ScrollView scroll=new ScrollView(this);body=new LinearLayout(this);body.setOrientation(1);body.setPadding(24,16,24,24);body.setBackgroundColor(Color.rgb(24,27,37));scroll.addView(body);setContentView(scroll);
  ImageView logo=new ImageView(this);logo.setImageResource(R.drawable.brand);logo.setScaleType(ImageView.ScaleType.FIT_CENTER);body.addView(logo,new LinearLayout.LayoutParams(-1,180));
  label("RomM-On-Demand — Engine Validator 1.0.0");status=label("Initializing...");
  server=input("Server URL",false);
  server.setInputType(
      android.text.InputType.TYPE_CLASS_TEXT |
      android.text.InputType.TYPE_TEXT_VARIATION_URI |
      android.text.InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
  server.setSingleLine(true);
  user=input("Username",false);password=input("Password",true);
  http=new CheckBox(this);http.setText("Explicitly allow unencrypted HTTP");body.addView(http);
  label("RAM cache (MiB)");cache=spinner(new String[]{"32","64","128","256"});cache.setSelection(1);
  connect=button("Connect & synchronize",this::connect);disconnect=button("Disconnect",this::disconnect);
  label("Library");platform=spinner(new String[]{"All platforms"});search=input("Search ROM files",false);selection=label("No ROM selected");
  choose=button("Select ROM",this::choose);
  cartridge=button("Run cartridge tests",()->validate(true));disc=button("Run disc tests",()->validate(false));
  results=label("");results.setTextIsSelectable(true);
  save=button("Save report to file",this::saveReport);
  export=button("Share report",this::export);
  run("Initializing",()->{version=Native.init(utf(new File(getFilesDir(),"ValidatorEngine").getAbsolutePath()),trustedPem());new JSONObject(decode(Native.json(0)));initial="PASS: Engine "+version+", ABI 1; initialization and settings JSON passed";},()->status.setText(initial));
 }
 static byte[] trustedPem() throws Exception {
  javax.net.ssl.TrustManagerFactory factory=javax.net.ssl.TrustManagerFactory.getInstance(javax.net.ssl.TrustManagerFactory.getDefaultAlgorithm());
  factory.init((java.security.KeyStore)null);
  StringBuilder pem=new StringBuilder();
  for(javax.net.ssl.TrustManager manager:factory.getTrustManagers()){
   if(!(manager instanceof javax.net.ssl.X509TrustManager))continue;
   for(java.security.cert.X509Certificate cert:((javax.net.ssl.X509TrustManager)manager).getAcceptedIssuers()){
    pem.append("-----BEGIN CERTIFICATE-----\n");
    pem.append(android.util.Base64.encodeToString(cert.getEncoded(),android.util.Base64.DEFAULT));
    pem.append("-----END CERTIFICATE-----\n");
   }
  }
  if(pem.length()==0)throw new IllegalStateException("Android trust manager returned no CA certificates");
  return utf(pem.toString());
 }
 interface Work {void run() throws Exception;}
 void run(String title,Work task,Runnable done){
  if(busy)return;busy=true;controls();status.setText(title);
  worker.submit(()->{try{task.run();runOnUiThread(()->{busy=false;done.run();controls();});}
  catch(Throwable e){runOnUiThread(()->{busy=false;status.setText("FAIL: "+e);controls();});}});
 }
 void controls(){connect.setEnabled(!busy&&!online);disconnect.setEnabled(!busy&&online);choose.setEnabled(!busy&&online);cartridge.setEnabled(!busy&&online&&selected!=null);disc.setEnabled(!busy&&online&&selected!=null);server.setEnabled(!busy&&!online);user.setEnabled(!busy&&!online);password.setEnabled(!busy&&!online);http.setEnabled(!busy&&!online);cache.setEnabled(!busy&&!online);export.setEnabled(!busy);save.setEnabled(!busy);}
 void connect(){
  String s=server.getText().toString(),u=user.getText().toString(),p=password.getText().toString();boolean allow=http.isChecked();capacity=Integer.parseInt(cache.getSelectedItem().toString());
  run("Connecting and synchronizing",()->{Native.connect(utf(s),utf(u),utf(p),allow,capacity);files=new JSONArray(decode(Native.json(1)));connected="PASS: Connected — "+files.length()+" files";},()->{
   online=true;password.setText("");status.setText(connected);TreeSet<String> names=new TreeSet<>();for(int i=0;i<files.length();i++)names.add(files.optJSONObject(i).optString("platform_slug"));ArrayList<String> items=new ArrayList<>();items.add("All platforms");items.addAll(names);platform.setAdapter(new ArrayAdapter<String>(this,android.R.layout.simple_spinner_dropdown_item,items));});
 }
 void disconnect(){run("Disconnecting",Native::disconnect,()->{online=false;selected=null;files=new JSONArray();selection.setText("No ROM selected");status.setText("Disconnected");});}
 void choose(){ArrayList<JSONObject> matches=new ArrayList<>();ArrayList<String> names=new ArrayList<>();String query=search.getText().toString().toLowerCase(Locale.ROOT),plat=platform.getSelectedItem().toString();
  for(int i=0;i<files.length();i++){JSONObject f=files.optJSONObject(i);if((plat.equals("All platforms")||plat.equals(f.optString("platform_slug")))&&f.optString("filename").toLowerCase(Locale.ROOT).contains(query)){matches.add(f);names.add(f.optString("filename")+" — "+f.optString("platform_slug"));}}
  new AlertDialog.Builder(this).setTitle("Select ROM ("+matches.size()+")").setItems(names.toArray(new String[0]),(d,n)->{selected=matches.get(n);selection.setText(names.get(n));controls();}).setNegativeButton("Cancel",null).show();
 }
 interface Test {String run() throws Exception;}
 void row(String name,String result,String detail)throws JSONException{JSONObject r=new JSONObject();r.put("test",name);r.put("status",result);r.put("detail",detail);rows.put(r);String line=result+" — "+name+"\n"+detail+"\n";runOnUiThread(()->results.append(line));}
 void test(String name,Test t)throws JSONException{try{row(name,"PASS",t.run());}catch(Exception e){row(name,"FAIL",e.toString());}}
 void require(boolean ok,String msg){if(!ok)throw new IllegalStateException(msg);}
 JSONObject stats()throws Exception{return new JSONObject(decode(Native.json(2)));}
 JSONObject cs()throws Exception{return stats().getJSONObject("cache");}
 String md5(long h,long size)throws Exception{MessageDigest digest=MessageDigest.getInstance("MD5");for(long off=0;off<size;){byte[] b=Native.read(h,off,(int)Math.min(block,size-off));require(b.length>0,"Premature EOF");digest.update(b);off+=b.length;}StringBuilder s=new StringBuilder();for(byte b:digest.digest())s.append(String.format(Locale.ROOT,"%02x",b&255));return s.toString();}
 void validate(boolean cart){JSONObject rom=selected;rows=new JSONArray();statistics="";results.setText("");run("Running ROM tests",()->{
  long size=rom.getLong("size_bytes");require(size>0,"Empty ROM");long h=Native.open(rom.getLong("file_id"));long start=System.nanoTime();try{
   JSONObject before=stats();
   test("EOF and short reads",()->{require(Native.read(h,size-1,32).length==1&&Native.read(h,size,32).length==0,"Wrong EOF count");return "Final byte and EOF correct";});
   if(size>block+16)test("Cross-block read",()->{byte[] a=Native.read(h,block-16,32),b=Native.read(h,block-16,16),c=Native.read(h,block,16);require(a.length==32&&b.length==16&&c.length==16&&Arrays.equals(Arrays.copyOfRange(a,0,16),b)&&Arrays.equals(Arrays.copyOfRange(a,16,32),c),"Cross-block mismatch");return "32 bytes match two separate reads";});else row("Cross-block read","SKIP","File too small");
   test("Cache reuse",()->{int n=(int)Math.min(size,2048);byte[] a=Native.read(h,0,n);long old=cs().getLong("cache_hits");byte[] b=Native.read(h,0,n);require(a.length==n&&Arrays.equals(a,b)&&cs().getLong("cache_hits")>old,"Cache reuse failed");return "Identical bytes and increased cache hits";});
   if(cart){if(size<=128L*block)test("Cartridge complete load",()->size+" bytes loaded; MD5 "+md5(h,size));else row("Cartridge complete load","SKIP","128 MiB safety limit");}
   else test("Disc sequential and random sector reads",()->{for(int i=0;i<64;i++){long off=Math.min(size-1,i*2048L);require(Native.read(h,off,2048).length==Math.min(2048,size-off),"Sequential read");}for(int i=0;i<24;i++){long off=(i*104729L*2048)%size;require(Native.read(h,off,2048).length==Math.min(2048,size-off),"Random read");if(i==7)Thread.sleep(600);}return "64 sequential and 24 deterministic random reads";});
   String expected=rom.optString("md5_hash","");if(size<=128L*block&&expected.length()==32)test("Catalog checksum integrity",()->{String actual=md5(h,size);require(actual.equalsIgnoreCase(expected),"MD5 mismatch");return actual;});else row("Catalog checksum integrity","SKIP","No MD5 or exceeds 128 MiB");
   test("Concurrent identical reads",()->{ExecutorService pool=Executors.newFixedThreadPool(4);try{int n=(int)Math.min(size,2048);List<Future<byte[]>> fs=new ArrayList<>();for(int i=0;i<4;i++)fs.add(pool.submit(()->Native.read(h,0,n)));byte[] a=fs.get(0).get();require(a.length==n,"Short read");for(Future<byte[]> f:fs)require(Arrays.equals(a,f.get()),"Concurrent mismatch");return "Four identical reads; deduplication not independently asserted";}finally{pool.shutdown();}});
   long limit=(long)capacity*block;if(size>limit+block)test("Cache pressure and eviction",()->{long old=cs().getLong("evictions");for(long off=0;off<=limit+block;off+=block)Native.read(h,off,1);JSONObject after=cs();require(after.getLong("cached_bytes")<=limit&&after.getLong("evictions")>old,"Capacity or eviction failed");return after.toString();});else row("Cache pressure and eviction","SKIP","ROM does not exceed cache");
   row("Malformed ranges, remote mutation, cancellation","SKIP","Shared controlled engine fixtures");
   statistics="Elapsed "+((System.nanoTime()-start)/1e9)+" seconds\nBefore: "+before+"\nAfter: "+stats();
  }finally{Native.close(h);}
 },()->{status.setText("ROM tests complete");results.append(statistics);});}
 String report(){return "RomM-On-Demand Engine Validator\nEngine: "+version+" ABI 1\nInitialization: "+initial+"\nConnection: "+connected+"\nOS: Android "+Build.VERSION.RELEASE+" API "+Build.VERSION.SDK_INT+"\nDevice: "+Build.MODEL+"\nCache MiB: "+capacity+"\nROM: "+(selected==null?"none":selected.optString("filename"))+"\n"+rows+"\n"+statistics;}
 void saveReport(){
  try{
   File dir=getExternalFilesDir("reports");
   if(dir==null)throw new java.io.IOException("External app storage unavailable");
   if(!dir.isDirectory()&&!dir.mkdirs())throw new java.io.IOException("Cannot create report directory");
   String stamp=new java.text.SimpleDateFormat("yyyyMMdd-HHmmss-SSS",Locale.ROOT).format(new Date());
   File file=new File(dir,"RomM-Validator-"+stamp+".txt");
   try(java.io.FileOutputStream out=new java.io.FileOutputStream(file)){out.write(utf(report()));}
   new AlertDialog.Builder(this).setTitle("Report saved").setMessage(file.getAbsolutePath()).setPositiveButton("OK",null).show();
  }catch(Exception e){new AlertDialog.Builder(this).setTitle("Save failed").setMessage(e.toString()).setPositiveButton("OK",null).show();}
 }
 void export(){String report=report();Intent intent=new Intent(Intent.ACTION_SEND);intent.setType("text/plain");intent.putExtra(Intent.EXTRA_TEXT,report);startActivity(Intent.createChooser(intent,"Export report"));}
}
