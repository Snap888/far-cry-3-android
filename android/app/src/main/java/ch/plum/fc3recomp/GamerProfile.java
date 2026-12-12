package ch.plum.fc3recomp;

import android.app.Activity;
import android.graphics.Point;
import android.view.Display;
import java.io.File;
import java.io.FileOutputStream;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import javax.xml.parsers.DocumentBuilderFactory;
import javax.xml.transform.OutputKeys;
import javax.xml.transform.TransformerFactory;
import javax.xml.transform.dom.DOMSource;
import javax.xml.transform.stream.StreamResult;
import org.w3c.dom.Document;
import org.w3c.dom.Element;

/** Far Cry 3 GamerProfile.xml graphics settings. Unknown XML nodes/attributes are preserved. */
final class GamerProfile {
    static final String[] QUALITY_LABELS={"Низкие","Средние","Высокие","Очень высокие","Максимальные"};
    static final String[] QUALITY_IDS={"low","medium","high","veryhigh","maximum"};
    static final class Settings {
        int width=1280,height=720,quality=1;
        boolean vsync=false,fullscreen=true,showFps=false;
    }
    private GamerProfile(){}
    static String[] resolutions(Activity a) {
        Point p=new Point();
        Display d=a.getWindowManager().getDefaultDisplay();
        d.getRealSize(p);
        int maxW=Math.max(p.x,p.y), maxH=Math.min(p.x,p.y);
        int nativeW=Math.min(maxW,(maxH*16)/9);
        nativeW=(nativeW/2)*2;
        java.util.TreeSet<String> out=new java.util.TreeSet<>((x,y)->{
            String[] ax=x.split("x"), ay=y.split("x");
            return Integer.compare(Integer.parseInt(ax[0]),Integer.parseInt(ay[0]));
        });
        for(int w=640;w<=nativeW;w+=160){
            int h=(w*9)/16;
            if(h>=360 && w<=nativeW && h<=maxH) out.add(w+"x"+h);
        }
        out.add(nativeW+"x"+((nativeW*9)/16));
        return out.toArray(new String[0]);
    }
    static Settings load(File file, Activity a) {
        Settings s=new Settings();
        if(!file.isFile()) return s;
        try {
            Document d=parse(file); Element r=child(d.getDocumentElement(),"RenderProfile");
            if(r==null)return s;
            s.width=integer(r,"ResolutionX",1280); s.height=integer(r,"ResolutionY",720);
            s.vsync=integer(r,"VSync",0)!=0; s.fullscreen=integer(r,"Fullscreen",1)!=0;
            s.showFps=integer(r,"ShowFPS",0)!=0;
            Element c=child(r,"CustomQuality");
            if(c!=null){ Element q=child(c,"quality"); if(q!=null)s.quality=infer(q); }
            String chosen=normalize(s.width,s.height,resolutions(a));
            String[] wh=chosen.split("x"); s.width=Integer.parseInt(wh[0]);s.height=Integer.parseInt(wh[1]);
        }catch(Exception e){android.util.Log.e("FC3Recomp","GAMERPROFILE_LOAD_FAILED",e);}
        return s;
    }
    static void save(File file,Settings s) throws Exception {
        if(s.width<640||s.height<360||s.width*9!=s.height*16) throw new java.io.IOException("Resolution must be 16:9 and at least 640x360");
        Document d=file.isFile()?parse(file):DocumentBuilderFactory.newInstance().newDocumentBuilder().newDocument();
        Element root=d.getDocumentElement();
        if(root==null){
            root=d.createElement("GamerProfile");d.appendChild(root);
            Element sound=d.createElement("SoundProfile");root.appendChild(sound);
            attr(sound,"MusicEnabled",1);attr(sound,"MasterVolume",100);attr(sound,"MicEnabled",0);
            attr(sound,"IncomingVoiceEnabled",0);attr(sound,"Language","russian");
            Element network=d.createElement("NetworkProfile");root.appendChild(network);
            attr(network,"VoiceChatEnabled",1);attr(network,"CustomMapMaxUploadRateInBitsOnline",10240000);
            attr(network,"OnlineEnginePort",9000);attr(network,"OnlineServicePort",9001);
            attr(network,"FileTransferHostPort",9002);attr(network,"FileTransferClientPort",9003);
            attr(network,"LanHostBroadcastPort",9004);attr(network,"LanClientBroadcastPort",9005);
            attr(network,"ScanFreePorts",1);attr(network,"ScanPortRange",1000);attr(network,"ScanPortStart",9000);
            network.appendChild(d.createElement("Accounts"));
            root.appendChild(d.createElement("GameProfile"));
            Element specific=d.createElement("ProfileSpecificGameProfile");root.appendChild(specific);
            attr(specific,"Sensitivity",1);attr(specific,"Invert_x",0);attr(specific,"Invert_y",0);
            attr(specific,"UseMouseSmooth",1);attr(specific,"Smoothness",0.2);attr(specific,"Smoothness_Ironsight",0.2);
            attr(specific,"HelpCrosshair",1);attr(specific,"Gamepad_vibration",1);attr(specific,"UseSubtitles",1);
            attr(specific,"TaggingEnabled",1);attr(specific,"WikiUpdatedEnabled",1);attr(specific,"CollectibleUpdatedEnabled",1);
            attr(specific,"TutorialUpdatedEnabled",1);attr(specific,"ObjectiveReminderEnabled",1);attr(specific,"Autosave",1);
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
        attr(r,"MSAALevel",0);attr(r,"AlphaToCoverage",0);attr(r,"SSAOLevel",s.quality>=3?2:s.quality>=2?1:0);attr(r,"SDSM",0);
        attr(r,"Fullscreen",s.fullscreen?1:0);attr(r,"Borderless",0);
        attr(r,"UseD3D11",0);attr(r,"D3D11MultithreadedRendering",0);
        attr(r,"WidescreenLetterbox",0);attr(r,"UseWidescreenFOV",1);attr(r,"FOVScaleFactor",1);
        attr(r,"EnableSubResolution",0);attr(r,"SubResolutionX",Math.max(640,(s.width*3)/4));attr(r,"SubResolutionY",Math.max(360,(s.height*3)/4));
        attr(r,"VSync",s.vsync?1:0);attr(r,"RefreshRate",60);attr(r,"GPUMaxBufferedFrames",1);attr(r,"ShowFPS",s.showFps?1:0);
        attr(r,"Brightness",1);attr(r,"Contrast",1);attr(r,"GammaRamp",1);attr(r,"AllowAsynchShaderLoading",1);
        Element c=child(r,"CustomQuality");if(c==null){c=d.createElement("CustomQuality");r.appendChild(c);}
        Element q=null;org.w3c.dom.NodeList nodes=c.getElementsByTagName("quality");
        for(int i=0;i<nodes.getLength();i++){Element e=(Element)nodes.item(i);if("custom".equals(e.getAttribute("id"))){q=e;break;}}
        if(q==null){q=d.createElement("quality");c.appendChild(q);}
        attr(q,"id","custom");attr(q,"ResolutionX",s.width);attr(q,"ResolutionY",s.height);
        String[] level=levels(s.quality);
        String[] names={"EnvironmentQuality","AntiPortalQuality","PortalQuality","PostFxQuality","TextureQuality","TextureResolutionQuality","WaterQuality","DepthPassQuality","VegetationQuality","TerrainQuality","GeometryQuality","AmbientQuality","DeferredAmbientQuality","ShadowQuality"};
        for(int i=0;i<names.length;i++)attr(q,names[i],level[i]);
        attr(q,"Hdr",s.quality>=3?1:0);attr(q,"HdrFP32",s.quality>=4?1:0);attr(q,"ReflectionHdr",s.quality>=4?1:0);
        attr(q,"EditorQuality","");attr(q,"EnableVertexBinding",1);
        File parent=file.getAbsoluteFile().getParentFile();if(!parent.isDirectory()&&!parent.mkdirs())throw new java.io.IOException("Cannot create "+parent);
        File tmp=new File(parent,file.getName()+".tmp");
        try(FileOutputStream out=new FileOutputStream(tmp)){
            var t=TransformerFactory.newInstance().newTransformer();t.setOutputProperty(OutputKeys.ENCODING,"UTF-8");t.setOutputProperty(OutputKeys.INDENT,"yes");
            t.transform(new DOMSource(d),new StreamResult(out));out.flush();out.getFD().sync();
        }
        parse(tmp);
        try{Files.move(tmp.toPath(),file.toPath(),StandardCopyOption.REPLACE_EXISTING,StandardCopyOption.ATOMIC_MOVE);}
        catch(Exception e){Files.move(tmp.toPath(),file.toPath(),StandardCopyOption.REPLACE_EXISTING);}
        parse(file);
    }
    static String normalize(int w,int h,String[] supported){
        String exact=w+"x"+h;for(String x:supported)if(x.equals(exact))return x;
        String best=supported[0];int delta=Integer.MAX_VALUE;
        for(String x:supported){int v=Math.abs(Integer.parseInt(x.split("x")[0])-w);if(v<delta){delta=v;best=x;}}
        return best;
    }
    private static String[] levels(int p){
        String v=p==0?"low":p==1?"medium":p==2?"high":p==3?"veryhigh":"ultra";
        String sh=p==0?"low":p==1?"low":p==2?"medium":p==3?"high":"veryhigh";
        return new String[]{v,"default",v,p<=1?"low":p==2?"medium":p==3?"high":"veryhigh",
            p==0?"low":p==1?"medium":p==2?"high":p==3?"veryhigh":"ultra",
            p==0?"low":p==1?"medium":p==2?"high":p==3?"veryhigh":"ultra",
            v,v,v,v,v,v,v,sh};
    }
    private static int infer(Element q){
        String v=q.getAttribute("EnvironmentQuality");
        if("ultra".equalsIgnoreCase(v))return 4;if("veryhigh".equalsIgnoreCase(v))return 3;
        if("high".equalsIgnoreCase(v))return 2;if("medium".equalsIgnoreCase(v))return 1;return 0;
    }
    private static Document parse(File f)throws Exception{
        // Android's built-in DocumentBuilderFactory does not consistently implement
        // the Apache disallow-doctype-decl feature. Calling setFeature() directly
        // throws ParserConfigurationException on affected Android releases and
        // prevents even a normal GamerProfile.xml from being saved.
        //
        // GamerProfile is a small, app-private UTF-8 file. Reject DTD/entity
        // declarations before parsing, then disable entity expansion in the DOM.
        long length=f.length();
        if(length>8L*1024L*1024L) throw new java.io.IOException("GamerProfile.xml is unexpectedly large");
        byte[] raw=Files.readAllBytes(f.toPath());
        String xml=new String(raw,java.nio.charset.StandardCharsets.UTF_8);
        if(java.util.regex.Pattern.compile("<!\\\\s*(?:DOCTYPE|ENTITY)\\\\b",java.util.regex.Pattern.CASE_INSENSITIVE)
                .matcher(xml).find()) {
            throw new java.io.IOException("DTD/entity declarations are not allowed in GamerProfile.xml");
        }
        DocumentBuilderFactory b=DocumentBuilderFactory.newInstance();
        b.setExpandEntityReferences(false);
        try { b.setXIncludeAware(false); } catch (UnsupportedOperationException ignored) { }
        return b.newDocumentBuilder().parse(new java.io.ByteArrayInputStream(raw));
    }
    private static Element child(Element e,String n){if(e==null)return null;for(org.w3c.dom.Node x=e.getFirstChild();x!=null;x=x.getNextSibling())if(x instanceof Element&&n.equals(x.getNodeName()))return(Element)x;return null;}
    private static int integer(Element e,String n,int d){try{return Integer.parseInt(e.getAttribute(n));}catch(Exception x){return d;}}
    private static void attr(Element e,String n,Object v){e.setAttribute(n,String.valueOf(v));}
}
