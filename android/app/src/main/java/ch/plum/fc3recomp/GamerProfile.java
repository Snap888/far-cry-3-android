package ch.plum.fc3recomp;

import android.app.Activity;
import android.graphics.Point;
import android.view.Display;
import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.LinkedHashMap;
import java.util.Map;
import javax.xml.parsers.DocumentBuilderFactory;
import javax.xml.transform.OutputKeys;
import javax.xml.transform.TransformerFactory;
import javax.xml.transform.dom.DOMSource;
import javax.xml.transform.stream.StreamResult;
import org.w3c.dom.Document;
import org.w3c.dom.Element;

/** Editable Far Cry 3 RenderProfile. Unknown XML is retained. */
final class GamerProfile {
    static final String[] QUALITY_VALUES={"low","medium","high","veryhigh","ultra"};
    static final class Settings {
        int width=640,height=360;
        final Map<String,String> values=new LinkedHashMap<>();
        Settings(){
            for(String item:RENDER_DEFAULTS){int eq=item.indexOf('=');values.put(item.substring(0,eq),item.substring(eq+1));}
            for(String key:QUALITY_FIELDS)values.put(key,"low");
            values.put("Hdr","1");values.put("HdrFP32","0");values.put("ReflectionHdr","0");
        }
        String get(String key,String fallback){return values.containsKey(key)?values.get(key):fallback;}
        void put(String key,String value){values.put(key,value);}
        int number(String key,int fallback){try{return Integer.parseInt(get(key,String.valueOf(fallback)));}catch(Exception e){return fallback;}}
        boolean enabled(String key,boolean fallback){return number(key,fallback?1:0)!=0;}
    }
    private static final String[] QUALITY_FIELDS={"EnvironmentQuality","AntiPortalQuality","PortalQuality","PostFxQuality","TextureQuality","TextureResolutionQuality","WaterQuality","DepthPassQuality","VegetationQuality","TerrainQuality","GeometryQuality","AmbientQuality","DeferredAmbientQuality","ShadowQuality"};
    private static final String[] RENDER_DEFAULTS={
        "MSAALevel=0","AlphaToCoverage=0","SSAOLevel=1","SDSM=0","Fullscreen=1","Borderless=0",
        "UseD3D11=0","D3D11MultithreadedRendering=0","WidescreenLetterbox=0","UseWidescreenFOV=1","FOVScaleFactor=1",
        "EnableSubResolution=0","SubResolutionX=480","SubResolutionY=270","VSync=0","RefreshRate=60",
        "DisableMip0Loading=0","GPUMaxBufferedFrames=1","ShowFPS=0","Brightness=1","Contrast=1","GammaRamp=1","AllowAsynchShaderLoading=1"
    };
    private GamerProfile(){}
    static String[] resolutions(Activity a){
        Point p=new Point();Display d=a.getWindowManager().getDefaultDisplay();d.getRealSize(p);
        int maxW=Math.max(p.x,p.y),maxH=Math.min(p.x,p.y),nativeW=Math.min(maxW,(maxH*16)/9);
        nativeW=(nativeW/2)*2;
        java.util.TreeSet<String> out=new java.util.TreeSet<>((x,y)->{
            String[] a1=x.split("x"),a2=y.split("x");
            int c=Integer.compare(Integer.parseInt(a1[0]),Integer.parseInt(a2[0]));
            return c!=0?c:Integer.compare(Integer.parseInt(a1[1]),Integer.parseInt(a2[1]));
        });
        // Keep common PC aspect ratios. Far Cry 3 stores both dimensions in
        // RenderProfile, so do not silently coerce a 4:3 profile (e.g. 800x600)
        // into a 16:9 mode when opening or saving the graphics page.
        int[][] ratios={{16,9},{16,10},{4,3}};
        for(int[] ratio:ratios){
            int limitW=Math.min(maxW,(maxH*ratio[0])/ratio[1]);
            for(int w=640;w<=limitW;w+=160){
                int h=w*ratio[1]/ratio[0];
                if(h>=360&&h<=maxH)out.add(w+"x"+h);
            }
            int fitW=(limitW/ratio[0])*ratio[0];
            int fitH=fitW*ratio[1]/ratio[0];
            if(fitW>=640&&fitH>=360&&fitH<=maxH)out.add(fitW+"x"+fitH);
        }
        return out.toArray(new String[0]);
    }
    static Settings load(File file,Activity a){
        Settings s=new Settings();if(!file.isFile())return s;
        try{
            Document d=parse(file);Element r=child(d.getDocumentElement(),"RenderProfile");if(r==null)return s;
            s.width=integer(r,"ResolutionX",640);s.height=integer(r,"ResolutionY",360);
            for(String item:RENDER_DEFAULTS){int eq=item.indexOf('=');String k=item.substring(0,eq);s.put(k,r.hasAttribute(k)?r.getAttribute(k):item.substring(eq+1));}
            Element c=child(r,"CustomQuality");
            if(c!=null){Element q=null;org.w3c.dom.NodeList ns=c.getElementsByTagName("quality");for(int i=0;i<ns.getLength();i++){Element x=(Element)ns.item(i);if("custom".equalsIgnoreCase(x.getAttribute("id"))){q=x;break;}}if(q==null&&ns.getLength()>0)q=(Element)ns.item(0);
                if(q!=null){for(String k:QUALITY_FIELDS)s.put(k,q.hasAttribute(k)?q.getAttribute(k):"low");s.put("Hdr",q.getAttribute("Hdr").isEmpty()?"1":q.getAttribute("Hdr"));s.put("HdrFP32",q.getAttribute("HdrFP32").isEmpty()?"0":q.getAttribute("HdrFP32"));s.put("ReflectionHdr",q.getAttribute("ReflectionHdr").isEmpty()?"0":q.getAttribute("ReflectionHdr"));}
            }
            String[] wh=normalize(s.width,s.height,resolutions(a)).split("x");s.width=Integer.parseInt(wh[0]);s.height=Integer.parseInt(wh[1]);
        }catch(Exception e){android.util.Log.e("FC3Recomp","GAMERPROFILE_LOAD_FAILED",e);}
        return s;
    }
    static void save(File file,Settings s)throws Exception{
        if(s.width<640||s.height<360||!(s.width*9==s.height*16||s.width*10==s.height*16||s.width*3==s.height*4))throw new java.io.IOException("Internal resolution must use 16:9, 16:10 or 4:3 aspect ratio and be at least 640x360");
        Document d=file.isFile()?parse(file):DocumentBuilderFactory.newInstance().newDocumentBuilder().newDocument();
        Element root=d.getDocumentElement();
        if(root==null){
            root=d.createElement("GamerProfile");d.appendChild(root);
            Element sound=d.createElement("SoundProfile");root.appendChild(sound);
            attr(sound,"MusicEnabled",1);attr(sound,"MasterVolume",100);attr(sound,"MicEnabled",0);attr(sound,"IncomingVoiceEnabled",0);attr(sound,"Language","russian");
            Element network=d.createElement("NetworkProfile");root.appendChild(network);
            attr(network,"VoiceChatEnabled",1);attr(network,"CustomMapMaxUploadRateInBitsOnline",10240000);attr(network,"OnlineEnginePort",9000);attr(network,"OnlineServicePort",9001);attr(network,"FileTransferHostPort",9002);attr(network,"FileTransferClientPort",9003);attr(network,"LanHostBroadcastPort",9004);attr(network,"LanClientBroadcastPort",9005);attr(network,"ScanFreePorts",1);attr(network,"ScanPortRange",1000);attr(network,"ScanPortStart",9000);network.appendChild(d.createElement("Accounts"));
            root.appendChild(d.createElement("GameProfile"));
            Element specific=d.createElement("ProfileSpecificGameProfile");root.appendChild(specific);
            attr(specific,"Sensitivity",1);attr(specific,"Invert_x",0);attr(specific,"Invert_y",0);attr(specific,"UseMouseSmooth",1);attr(specific,"Smoothness",0.2);attr(specific,"Smoothness_Ironsight",0.2);attr(specific,"HelpCrosshair",1);attr(specific,"Gamepad_vibration",1);attr(specific,"UseSubtitles",1);attr(specific,"UseGamePad",1);attr(specific,"GamepadAnswered",1);attr(specific,"TaggingEnabled",1);attr(specific,"WikiUpdatedEnabled",1);attr(specific,"CollectibleUpdatedEnabled",1);attr(specific,"TutorialUpdatedEnabled",1);attr(specific,"ObjectiveReminderEnabled",1);attr(specific,"Autosave",1);
            Element fire=d.createElement("FireConfig");attr(fire,"QualitySetting","VeryHigh");specific.appendChild(fire);
            Element tree=d.createElement("RealTreeProfile");attr(tree,"Quality","High");root.appendChild(tree);
            Element engine=d.createElement("EngineProfile");root.appendChild(engine);
            Element physics=d.createElement("PhysicConfig");attr(physics,"QualitySetting","VeryHigh");engine.appendChild(physics);
            Element qc=d.createElement("QcConfig");attr(qc,"GatherFPS",1);attr(qc,"GatherAICnt",1);attr(qc,"GatherDialogs",0);attr(qc,"IsQcTester",0);engine.appendChild(qc);
            engine.appendChild(d.createElement("InputConfig"));engine.appendChild(d.createElement("ZoneConfig"));
            Element uplay=d.createElement("UplayProfile");attr(uplay,"LockString","");root.appendChild(uplay);
        }
        Element r=child(root,"RenderProfile");if(r==null){r=d.createElement("RenderProfile");root.appendChild(r);}
        attr(r,"ResolutionX",s.width);attr(r,"ResolutionY",s.height);
        attr(r,"Quality","custom");attr(r,"QualityEditor","editor_ps3");
        for(String item:RENDER_DEFAULTS){int eq=item.indexOf('=');String k=item.substring(0,eq);attr(r,k,s.get(k,item.substring(eq+1)));}
        Element c=child(r,"CustomQuality");if(c==null){c=d.createElement("CustomQuality");r.appendChild(c);}
        Element q=null;org.w3c.dom.NodeList ns=c.getElementsByTagName("quality");
        for(int i=0;i<ns.getLength();i++){Element x=(Element)ns.item(i);if("custom".equalsIgnoreCase(x.getAttribute("id"))){q=x;break;}}
        if(q==null){q=d.createElement("quality");c.appendChild(q);}
        attr(q,"id","custom");attr(q,"ResolutionX",s.width);attr(q,"ResolutionY",s.height);
        for(String k:QUALITY_FIELDS)attr(q,k,s.get(k,"medium"));
        for(String k:new String[]{"Hdr","HdrFP32","ReflectionHdr"})attr(q,k,s.get(k,"0"));
        attr(q,"EditorQuality","");attr(q,"EnableVertexBinding",1);
        File parent=file.getAbsoluteFile().getParentFile();if(!parent.isDirectory()&&!parent.mkdirs())throw new java.io.IOException("Cannot create "+parent);
        File tmp=new File(parent,file.getName()+".tmp");
        try(FileOutputStream out=new FileOutputStream(tmp)){var t=TransformerFactory.newInstance().newTransformer();t.setOutputProperty(OutputKeys.ENCODING,"UTF-8");t.setOutputProperty(OutputKeys.INDENT,"yes");t.transform(new DOMSource(d),new StreamResult(out));out.flush();out.getFD().sync();}
        parse(tmp);
        try{Files.move(tmp.toPath(),file.toPath(),StandardCopyOption.REPLACE_EXISTING,StandardCopyOption.ATOMIC_MOVE);}catch(Exception e){Files.move(tmp.toPath(),file.toPath(),StandardCopyOption.REPLACE_EXISTING);}
        parse(file);
    }
    static String[] qualityFields(){return QUALITY_FIELDS.clone();}
    static String normalize(int w,int h,String[] supported){String exact=w+"x"+h;for(String x:supported)if(x.equals(exact))return x;String best=supported[0];int delta=Integer.MAX_VALUE;for(String x:supported){int v=Math.abs(Integer.parseInt(x.split("x")[0])-w);if(v<delta){delta=v;best=x;}}return best;}
    private static Document parse(File f)throws Exception{
        long length=f.length();if(length>8L*1024L*1024L)throw new java.io.IOException("GamerProfile.xml is unexpectedly large");
        byte[] raw=Files.readAllBytes(f.toPath());String xml=new String(raw,StandardCharsets.UTF_8);
        if(java.util.regex.Pattern.compile("<!\\\\s*(?:DOCTYPE|ENTITY)\\\\b",java.util.regex.Pattern.CASE_INSENSITIVE).matcher(xml).find())throw new java.io.IOException("DTD/entity declarations are not allowed");
        DocumentBuilderFactory b=DocumentBuilderFactory.newInstance();b.setExpandEntityReferences(false);try{b.setXIncludeAware(false);}catch(UnsupportedOperationException ignored){}
        return b.newDocumentBuilder().parse(new java.io.ByteArrayInputStream(raw));
    }
    private static Element child(Element e,String n){if(e==null)return null;for(org.w3c.dom.Node x=e.getFirstChild();x!=null;x=x.getNextSibling())if(x instanceof Element&&n.equals(x.getNodeName()))return(Element)x;return null;}
    private static int integer(Element e,String n,int d){try{return Integer.parseInt(e.getAttribute(n));}catch(Exception x){return d;}}
    private static void attr(Element e,String n,Object v){e.setAttribute(n,String.valueOf(v));}
}