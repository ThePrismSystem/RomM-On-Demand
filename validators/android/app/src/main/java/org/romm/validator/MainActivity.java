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
import android.graphics.Typeface;
import java.io.File;

public class MainActivity extends Activity {
 final ExecutorService worker=Executors.newSingleThreadExecutor();
 LinearLayout body, connection, library;
 EditText server,user,password,search;
 Spinner cache,platform,category;
 TextView status,results,selection;
 Button connect,disconnect,choose,validateButton,export,save;
 Typeface regular,bold,mono;
 CheckBox http;
 JSONArray files=new JSONArray(), rows=new JSONArray();
 JSONObject selected;
 String version="unknown", initial="Not tested", connected="Not tested";
 boolean busy=false, online=false;
 int capacity=64;
 static byte[] utf(String s){return s.getBytes(StandardCharsets.UTF_8);}
 static String decode(byte[] b){return new String(b,StandardCharsets.UTF_8);}
 int dp(int value){return Math.round(value*getResources().getDisplayMetrics().density);}
 ArrayAdapter<String> fontAdapter(String[] values){
  return new ArrayAdapter<String>(this,android.R.layout.simple_spinner_dropdown_item,values){
   @Override public View getView(int position,View convertView,android.view.ViewGroup parent){
    View v=super.getView(position,convertView,parent);if(v instanceof TextView)((TextView)v).setTypeface(regular);return v;
   }
   @Override public View getDropDownView(int position,View convertView,android.view.ViewGroup parent){
    View v=super.getDropDownView(position,convertView,parent);if(v instanceof TextView)((TextView)v).setTypeface(regular);return v;
   }
  };
 }
 TextView label(String s){TextView t=new TextView(this);t.setText(s);t.setPadding(dp(8),dp(8),dp(8),dp(8));t.setTypeface(regular);body.addView(t);return t;}
 Button button(String s,Runnable r){Button b=new Button(this);b.setText(s);b.setTypeface(bold);b.setMinHeight(dp(48));b.setOnClickListener(v->r.run());body.addView(b);return b;}
 EditText input(String hint,boolean secret){EditText e=new EditText(this);e.setHint(hint);e.setTypeface(regular);e.setSingleLine(true);if(secret)e.setInputType(129);body.addView(e);return e;}
 Spinner spinner(String[] values){Spinner s=new Spinner(this);s.setAdapter(fontAdapter(values));body.addView(s);return s;}
 @Override public void onCreate(Bundle b){
  super.onCreate(b);
  regular=Typeface.createFromAsset(getAssets(),"NotoSans-Regular.ttf");
  bold=Typeface.createFromAsset(getAssets(),"NotoSans-Bold.ttf");
  mono=Typeface.createFromAsset(getAssets(),"NotoSansMono-Regular.ttf");
  ScrollView scroll=new ScrollView(this);body=new LinearLayout(this);body.setOrientation(1);body.setPadding(dp(24),dp(16),dp(24),dp(24));body.setBackgroundColor(Color.rgb(24,27,37));scroll.addView(body);setContentView(scroll);
  ImageView logo=new ImageView(this);logo.setImageResource(R.drawable.brand);logo.setScaleType(ImageView.ScaleType.FIT_CENTER);body.addView(logo,new LinearLayout.LayoutParams(-1,dp(104)));
  label("RomM-On-Demand Validator 1.2.0").setTypeface(bold);status=label("Initializing...");
  server=input("Server URL",false);user=input("Username",false);password=input("Password",true);
  http=new CheckBox(this);http.setText("Explicitly allow unencrypted HTTP");http.setTypeface(regular);body.addView(http);
  label("RAM cache (MiB)");cache=spinner(new String[]{"32","64","128","256"});cache.setSelection(1);
  connect=button("Connect & synchronize",this::connect);disconnect=button("Disconnect",this::disconnect);
  label("Library");category=spinner(new String[]{"All content","game","update","dlc","firmware","unclassified"});platform=spinner(new String[]{"All platforms"});search=input("Search content",false);selection=label("No content selected");
  choose=button("Select content",this::choose);
  validateButton=button("Run validation",this::validate);
  results=label("");results.setTypeface(mono);results.setTextIsSelectable(true);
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
 void controls(){connect.setEnabled(!busy&&!online);disconnect.setEnabled(!busy&&online);choose.setEnabled(!busy&&online);validateButton.setEnabled(!busy&&online&&selected!=null);category.setEnabled(!busy&&online);platform.setEnabled(!busy&&online);search.setEnabled(!busy&&online);server.setEnabled(!busy&&!online);user.setEnabled(!busy&&!online);password.setEnabled(!busy&&!online);http.setEnabled(!busy&&!online);cache.setEnabled(!busy&&!online);export.setEnabled(!busy);save.setEnabled(!busy);}
 void connect(){
  String s=server.getText().toString(),u=user.getText().toString(),p=password.getText().toString();boolean allow=http.isChecked();capacity=Integer.parseInt(cache.getSelectedItem().toString());
  if(busy)return;rows=new JSONArray();results.setText("");
  run("Connecting and synchronizing",()->{Native.connect(utf(s),utf(u),utf(p),allow,capacity);files=new JSONArray(decode(Native.json(1)));if(Native.checkCatalog(this)!=0){Native.disconnect();throw new IllegalStateException("Catalog validation failed");}connected="PASS: Connected — "+files.length()+" files";},()->{
   online=true;password.setText("");status.setText(connected);TreeSet<String> names=new TreeSet<>();for(int i=0;i<files.length();i++)names.add(files.optJSONObject(i).optString("platform_slug"));ArrayList<String> items=new ArrayList<>();items.add("All platforms");items.addAll(names);platform.setAdapter(fontAdapter(items.toArray(new String[0])));});
 }
 void disconnect(){run("Disconnecting",Native::disconnect,()->{online=false;selected=null;files=new JSONArray();selection.setText("No content selected");status.setText("Disconnected");});}
 void choose(){ArrayList<JSONObject> matches=new ArrayList<>();ArrayList<String> names=new ArrayList<>();String query=search.getText().toString().toLowerCase(Locale.ROOT),plat=platform.getSelectedItem().toString(),cat=category.getSelectedItem().toString();
  for(int i=0;i<files.length();i++){JSONObject f=files.optJSONObject(i);if((cat.equals("All content")||cat.equals(contentCategory(f)))&&(plat.equals("All platforms")||plat.equals(f.optString("platform_slug")))&&f.optString("filename").toLowerCase(Locale.ROOT).contains(query)){matches.add(f);names.add(f.optString("filename")+" — "+f.optString("platform_slug")+" / "+contentCategory(f));}}
  new AlertDialog.Builder(this).setTitle("Select content ("+matches.size()+")").setItems(names.toArray(new String[0]),(d,n)->{selected=matches.get(n);selection.setText(names.get(n));controls();}).setNegativeButton("Cancel",null).show();
 }
 static String contentCategory(JSONObject f){return f.isNull("category")?"unclassified":f.optString("category","unclassified");}
 public void nativeReport(byte[] name,byte[] state,byte[] detail){
  String test=decode(name),status=decode(state),message=decode(detail);
  try{
   JSONObject r=new JSONObject();r.put("test",test);r.put("status",status);r.put("detail",message);rows.put(r);
   String line=status+" — "+test+"\n"+message+"\n";
   runOnUiThread(()->results.append(line));
  }catch(JSONException e){throw new IllegalStateException(e);}
 }
 void validate(){
  if(selected==null||busy)return;
  final long id=selected.optLong("file_id");
  final int[] code={1};
  run("Validating selected content",()->{code[0]=Native.checkFile(id,this);},()->status.setText(code[0]==0?"Validation passed":"Validation completed with failures"));
 }
 String report(){return "RomM-On-Demand Validator 1.2.0\nEngine: "+version+" ABI 1\nInitialization: "+initial+"\nConnection: "+connected+"\nOS: Android "+Build.VERSION.RELEASE+" API "+Build.VERSION.SDK_INT+"\nDevice: "+Build.MODEL+"\nCache MiB: "+capacity+"\nContent: "+(selected==null?"none":selected.optString("filename"))+"\n"+rows;}
 void saveReport(){
  try{
   File dir=getExternalFilesDir("reports");
   if(dir==null)throw new java.io.IOException("External app storage unavailable");
   if(!dir.isDirectory()&&!dir.mkdirs())throw new java.io.IOException("Cannot create report directory");
   String stamp=new java.text.SimpleDateFormat("yyyyMMdd-HHmmss-SSS",Locale.ROOT).format(new Date());
   File file=new File(dir,"RomM-On-Demand-Validator-"+stamp+".txt");
   try(java.io.FileOutputStream out=new java.io.FileOutputStream(file)){out.write(utf(report()));}
   new AlertDialog.Builder(this).setTitle("Report saved").setMessage(file.getAbsolutePath()).setPositiveButton("OK",null).show();
  }catch(Exception e){new AlertDialog.Builder(this).setTitle("Save failed").setMessage(e.toString()).setPositiveButton("OK",null).show();}
 }
 void export(){String report=report();Intent intent=new Intent(Intent.ACTION_SEND);intent.setType("text/plain");intent.putExtra(Intent.EXTRA_TEXT,report);startActivity(Intent.createChooser(intent,"Export report"));}
}
