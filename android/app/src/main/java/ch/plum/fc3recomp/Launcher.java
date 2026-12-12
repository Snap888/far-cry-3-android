package ch.plum.fc3recomp;

import android.app.Activity;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

/**
 * The start screen: game data status and import, settings, play. Built in code (localized
 * via res/values* strings.xml), usable with touch, a mouse and the gamepad (D-pad moves the
 * focus, A selects, B goes back).
 */
final class Launcher {
    interface Actions {
        void play();
        void importFolder();
        void importZip();
        void cancelImport();
        void onLanguageChanged(String lang);
        void clearJitCache();
        String jitCacheInfo();
        void importCustomDriver();
        void removeCustomDriver();
        String customDriverName();
        void copyLog();
        void exportLog();
        void configureTouchControls();
        GamerProfile.Settings loadGraphicsSettings();
        void saveGraphicsSettings(GamerProfile.Settings settings) throws Exception;
        String[] graphicsResolutions();
        void quit();
    }

    static final int ACCENT = Color.rgb(255, 196, 0), ACCENT2 = Color.rgb(0, 200, 255);
    static final int TEXT = Color.rgb(236, 240, 246), DIM = Color.rgb(150, 160, 178);

    final View root;
    private final Activity a;
    private final Actions act;
    private final SharedPreferences prefs;
    private final LinearLayout panel;
    private final TextView subView, verView, statusTitle, statusText;
    private final String versionName;
    private final ProgressBar bar;
    private boolean ready, importing;
    private String page = "main";
    private GamerProfile.Settings graphicsDraft;

    Launcher(Activity a, SharedPreferences prefs, Actions act) {
        this.a = a; this.prefs = prefs; this.act = act;
        FrameLayout fl = new FrameLayout(a);
        fl.addView(new Backdrop(a), new FrameLayout.LayoutParams(-1, -1));

        LinearLayout row = new LinearLayout(a);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setPadding(dp(56), dp(40), dp(56), dp(36));

        // left: title
        LinearLayout left = new LinearLayout(a);
        left.setOrientation(LinearLayout.VERTICAL);
        left.setGravity(Gravity.CENTER_VERTICAL);
        TextView t1 = text("FAR CRY 3", 44, TEXT, true);
        t1.setTypeface(Typeface.create(Typeface.DEFAULT_BOLD, Typeface.BOLD_ITALIC));
        t1.setLetterSpacing(0.02f);
        TextView t2 = text("RECOMP", 54, ACCENT, true);
        t2.setTypeface(Typeface.create(Typeface.DEFAULT_BOLD, Typeface.BOLD_ITALIC));
        t2.setPadding(0, dp(-14), 0, 0);
        subView = text(S.t(MainActivity.nativeIsLazyJit() ? R.string.app_subtitle_lazy : R.string.app_subtitle), 16, DIM, false);
        subView.setPadding(dp(2), dp(10), 0, 0);
        String ver = "";
        try { ver = a.getPackageManager().getPackageInfo(a.getPackageName(), 0).versionName; } catch (Exception ignored) { }
        versionName = MainActivity.nativeIsLazyJit() ? ver + " · Lazy JIT" : ver;
        verView = text(S.f(R.string.version, versionName), 13, Color.argb(160, 150, 160, 178), false);
        verView.setPadding(dp(2), dp(4), 0, 0);
        left.addView(t1); left.addView(t2); left.addView(subView); left.addView(verView);
        left.setPadding(0, 0, dp(28), 0);
        // the title stays on one line: on narrow screens both words shrink together
        t1.setMaxLines(1); t2.setMaxLines(1);
        t1.addOnLayoutChangeListener((view, l, t, r, b, ol, ot, or, ob) -> {
            int avail = (r - l) - t1.getPaddingLeft() - t1.getPaddingRight();
            if (avail <= 0 || r - l == or - ol) return;
            android.graphics.Paint pt = new android.graphics.Paint(t1.getPaint());
            float full = 54 * a.getResources().getDisplayMetrics().scaledDensity;
            pt.setTextSize(full);
            float w = pt.measureText("FAR CRY 3") * 1.06f;          // the longer word, italic overhang
            float size = w > avail ? full * avail / w : full;
            int gap = -Math.round(dp(14) * size / full);        // the tight line gap shrinks with the words
            t1.post(() -> { t1.setTextSize(android.util.TypedValue.COMPLEX_UNIT_PX, size); t2.setTextSize(android.util.TypedValue.COMPLEX_UNIT_PX, size); t2.setPadding(0, gap, 0, 0); });
        });
        row.addView(left, new LinearLayout.LayoutParams(0, -1, 1f));

        // right: status card + menu
        LinearLayout right = new LinearLayout(a);
        right.setOrientation(LinearLayout.VERTICAL);
        right.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout card = new LinearLayout(a);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(20), dp(16), dp(20), dp(16));
        card.setBackground(round(Color.argb(150, 18, 22, 32), dp(14), Color.argb(60, 255, 255, 255)));
        statusTitle = text("", 15, TEXT, true);
        statusText = text("", 13, DIM, false);
        statusText.setPadding(0, dp(4), 0, 0);
        bar = new ProgressBar(a, null, android.R.attr.progressBarStyleHorizontal);
        bar.setMax(1000);
        bar.setVisibility(View.GONE);
        bar.setProgressTintList(android.content.res.ColorStateList.valueOf(ACCENT));
        card.addView(statusTitle); card.addView(statusText);
        card.addView(bar, new LinearLayout.LayoutParams(-1, dp(10)));
        right.addView(card, new LinearLayout.LayoutParams(-1, -2));
        panel = new LinearLayout(a);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setPadding(0, dp(14), 0, dp(4));
        android.widget.ScrollView sv = new android.widget.ScrollView(a);
        sv.setVerticalScrollBarEnabled(false);
        sv.setFillViewport(false);
        sv.addView(panel, new android.widget.FrameLayout.LayoutParams(-1, -2));
        right.addView(sv, new LinearLayout.LayoutParams(-1, 0, 1f));
        row.addView(right, new LinearLayout.LayoutParams(dp(460), -1));

        fl.addView(row, new FrameLayout.LayoutParams(-1, -1));
        root = fl;
    }

    /** Re-reads localized texts after the user changes the language in Settings. */
    void refreshTexts() {
        subView.setText(S.t(MainActivity.nativeIsLazyJit() ? R.string.app_subtitle_lazy : R.string.app_subtitle));
        verView.setText(S.f(R.string.version, versionName));
        if (!importing) {
            statusTitle.setText(S.t(ready ? R.string.status_ready : R.string.status_none));
        }
        refreshPage();
    }

    // ------------------------------------------------------------------ state
    void setReady(boolean ready, String detail) {
        this.ready = ready;
        if (importing) return;
        statusTitle.setText(S.t(ready ? R.string.status_ready : R.string.status_none));
        statusTitle.setTextColor(ready ? Color.rgb(120, 230, 140) : ACCENT);
        statusText.setText(detail);
        bar.setVisibility(View.GONE);
        if (page.equals("main")) showMain();
    }

    void importStarted() {
        importing = true;
        statusTitle.setText(S.t(R.string.status_importing));
        statusTitle.setTextColor(ACCENT);
        statusText.setText(S.t(R.string.status_counting));
        bar.setVisibility(View.VISIBLE); bar.setProgress(0);
        page = "import-run";
        panel.removeAllViews();
        View c = button(S.t(R.string.btn_cancel), false, x -> act.cancelImport());
        panel.addView(c);
        c.requestFocus();
    }

    void importProgress(String file, long done, long total, long bps) {
        if (total > 0) bar.setProgress((int) (1000.0 * done / total));
        String eta = "";
        if (bps > 0 && total > done) {
            long s = (total - done) / bps;
            eta = S.f(R.string.import_eta, s / 60, s % 60);
        }
        statusText.setText(S.f(R.string.import_progress,
                done / 1e9, total / 1e9, bps / 1e6, eta, file));
    }

    void importFinished(boolean ok, String msg) {
        importing = false;
        bar.setVisibility(View.GONE);
        statusTitle.setText(S.t(ok ? R.string.status_ready : R.string.status_import_failed));
        statusTitle.setTextColor(ok ? Color.rgb(120, 230, 140) : Color.rgb(255, 110, 90));
        statusText.setText(msg);
        ready = ok || ready;
        showMain();
    }

    /** Gamepad B / Back: one page up; true when handled. */
    boolean back() {
        if (importing) return true;
        if (!page.equals("main")) { showMain(); return true; }
        return false;
    }

    private void leave() {
        if (!"graphics".equals(page) || graphicsDraft == null) return;
        try { act.saveGraphicsSettings(graphicsDraft); graphicsDraft=null; setStatusNotice(S.t(R.string.graphics_saved)); }
        catch(Exception e){ setStatusNotice(S.f(R.string.graphics_save_failed,String.valueOf(e.getMessage()))); }
    }

    // ------------------------------------------------------------------ pages
    void showMain() {
        leave();
        page = "main";
        panel.removeAllViews();
        View play = button(S.t(R.string.btn_play), true, x -> { if (ready) act.play(); });
        play.setEnabled(ready);
        play.setAlpha(ready ? 1f : 0.35f);
        panel.addView(play);
        panel.addView(button(S.t(ready ? R.string.btn_reimport : R.string.btn_import), !ready, x -> showImport()));
        panel.addView(button(S.t(R.string.btn_graphics), false, x -> showGraphicsSettings()));
        panel.addView(button(S.t(R.string.btn_settings), false, x -> showSettings()));
        panel.addView(button(S.t(R.string.btn_quit), false, x -> act.quit()));
        panel.getChildAt(ready ? 0 : 1).requestFocus();
    }

    void showImport() {
        leave();
        page = "import";
        panel.removeAllViews();
        TextView info = text(S.t(R.string.import_info), 13, DIM, false);
        info.setPadding(dp(4), 0, dp(4), dp(10));
        panel.addView(info);
        View f = button(S.t(R.string.btn_pick_folder), true, x -> act.importFolder());
        panel.addView(f);
        panel.addView(button(S.t(R.string.btn_pick_zip), false, x -> act.importZip()));
        panel.addView(button(S.t(R.string.btn_back), false, x -> showMain()));
        f.requestFocus();
    }

    // settings: key, labelRes, values (stored), labelsRes (0 = native language names)
    static final String[] SETTING_KEYS = { "lang", "voice_lang", "driver", "fps", "touch", "log" };
    static final int[] SETTING_LABELS = { R.string.set_lang, R.string.set_voice_lang, R.string.set_driver, R.string.set_fps, R.string.set_touch, R.string.set_log };
    static final String[] SETTING_VALS = {
            "English|German|French|Italian|Spanish|Russian",
            "English|German|French|Italian|Spanish|Russian",
            "auto|turnip|system|custom",
            "60|30",
            "auto|on|off",
            "0|1",
    };
    static final int[] SETTING_VAL_LABELS = { 0, 0, R.string.set_driver_vals, R.string.set_fps_vals, R.string.set_touch_vals, R.string.set_log_vals };
    static final String[] LANG_NAMES = { "English", "Deutsch", "Français", "Italiano", "Español", "Русский" };

    static String get(SharedPreferences p, String key) {
        if (key.equals("lang") && !p.contains("lang")) return S.defaultLang();
        if (key.equals("voice_lang") && !p.contains("voice_lang")) return get(p, "lang");
        for (int i = 0; i < SETTING_KEYS.length; i++)
            if (SETTING_KEYS[i].equals(key)) return p.getString(key, SETTING_VALS[i].split("\\|")[0]);
        return "";
    }

    /** Shows the current page again (after a dialog or language change). */
    void refreshPage() {
        switch (page) {
            case "settings": showSettings(); break;
            case "import": showImport(); break;
            case "graphics": showGraphicsSettings(); break;
            default: showMain();
        }
    }

    void showSettings() {
        leave();
        page = "settings";
        panel.removeAllViews();
        View first = null;
        for (int idx = 0; idx < SETTING_KEYS.length; idx++) {
            final String key = SETTING_KEYS[idx];
            final int labelRes = SETTING_LABELS[idx];
            final String[] vals = SETTING_VALS[idx].split("\\|");
            final String[] labels = SETTING_VAL_LABELS[idx] == 0 ? LANG_NAMES : S.list(SETTING_VAL_LABELS[idx]);
            TextView b = (TextView) button("", false, null);
            Runnable refresh = () -> {
                String cur = get(prefs, key);
                int i = 0; for (int k = 0; k < vals.length; k++) if (vals[k].equals(cur)) i = k;
                String valLabel = labels[Math.min(i, labels.length - 1)];
                if (key.equals("driver") && "custom".equals(vals[i])) {
                    String cname = act.customDriverName();
                    valLabel = (cname != null && !cname.isEmpty())
                            ? S.f(R.string.drv_custom_label, cname)
                            : S.t(R.string.drv_custom_none);
                }
                b.setText(S.f(R.string.setting_line, S.t(labelRes), valLabel));
            };
            refresh.run();
            b.setOnClickListener(x -> {
                String cur = get(prefs, key);
                int i = 0; for (int k = 0; k < vals.length; k++) if (vals[k].equals(cur)) i = k;
                String next = vals[(i + 1) % vals.length];
                prefs.edit().putString(key, next).apply();
                if (key.equals("lang")) act.onLanguageChanged(next);
                else refresh.run();
            });
            panel.addView(b);
            if (first == null) first = b;
            if (key.equals("driver")) {
                panel.addView(button(S.t(R.string.btn_import_driver), false, x -> act.importCustomDriver()));
                String cname = act.customDriverName();
                if (cname != null && !cname.isEmpty()) {
                    panel.addView(button(S.f(R.string.btn_remove_driver, cname), false, x -> {
                        act.removeCustomDriver();
                        showSettings();
                    }));
                }
            }
        }
        if (MainActivity.nativeIsLazyJit()) {
            String info = act.jitCacheInfo();
            String label = info != null && !info.isEmpty()
                    ? S.f(R.string.btn_clear_jit_size, info)
                    : S.t(R.string.btn_clear_jit);
            panel.addView(button(label, false, x -> { act.clearJitCache(); showSettings(); }));
        }
        panel.addView(button(S.t(R.string.btn_touch_setup), false, x -> act.configureTouchControls()));
        panel.addView(button(S.t(R.string.btn_copy_log), false, x -> act.copyLog()));
        panel.addView(button(S.t(R.string.btn_export_log), false, x -> act.exportLog()));
        TextView note = text(S.t(R.string.settings_note), 12, DIM, false);
        note.setPadding(dp(4), dp(6), dp(4), dp(6));
        panel.addView(note);
        panel.addView(button(S.t(R.string.btn_back), false, x -> showMain()));
        if (first != null) first.requestFocus();
    }

    void setStatusNotice(String msg) {
        statusText.setText(msg);
    }

    void showGraphicsSettings() {
        leave();
        page="graphics";
        graphicsDraft=act.loadGraphicsSettings();
        panel.removeAllViews();
        TextView info=text(S.t(R.string.graphics_info),13,DIM,false);
        info.setPadding(dp(4),0,dp(4),dp(8));panel.addView(info);
        addGraphicsChoice(R.string.graphics_resolution,"ResolutionX",act.graphicsResolutions(),null,true);
        addGraphicsSection(R.string.graphics_render_section);
        addGraphicsChoice(R.string.graphics_msaa,"MSAALevel",new String[]{"0","2","4","8"},S.list(R.string.graphics_msaa_levels),false);
        addGraphicsChoice(R.string.graphics_ssao,"SSAOLevel",new String[]{"0","1","2","3"},S.list(R.string.graphics_ssao_levels),false);
        addGraphicsChoice(R.string.graphics_buffered_frames,"GPUMaxBufferedFrames",new String[]{"1","2","3"},null,false);
        addGraphicsChoice(R.string.graphics_refresh_rate,"RefreshRate",new String[]{"30","40","50","60","72","90","120","144"},null,false);
        addGraphicsToggle(R.string.graphics_alpha_to_coverage,"AlphaToCoverage");
        addGraphicsToggle(R.string.graphics_sds,"SDSM");
        addGraphicsToggle(R.string.graphics_fullscreen,"Fullscreen");
        addGraphicsToggle(R.string.graphics_borderless,"Borderless");
        addGraphicsToggle(R.string.graphics_vsync,"VSync");
        addGraphicsToggle(R.string.graphics_show_fps,"ShowFPS");
        addGraphicsToggle(R.string.graphics_disable_mip0,"DisableMip0Loading");
        addGraphicsToggle(R.string.graphics_async_shaders,"AllowAsynchShaderLoading");
        addGraphicsToggle(R.string.graphics_use_d3d11,"UseD3D11");
        addGraphicsToggle(R.string.graphics_d3d11_multithread,"D3D11MultithreadedRendering");
        addGraphicsToggle(R.string.graphics_letterbox,"WidescreenLetterbox");
        addGraphicsToggle(R.string.graphics_widescreen_fov,"UseWidescreenFOV");
        addGraphicsToggle(R.string.graphics_subresolution,"EnableSubResolution");
        addSubResolutionScale();
        addGraphicsSlider(R.string.graphics_fov_scale,"FOVScaleFactor");
        addGraphicsSection(R.string.graphics_quality_section);
        String[] q=GamerProfile.QUALITY_VALUES;
        int[] labels={R.string.quality_environment,R.string.quality_antiportal,R.string.quality_portal,R.string.quality_postfx,R.string.quality_texture,R.string.quality_texture_resolution,R.string.quality_water,R.string.quality_depth,R.string.quality_vegetation,R.string.quality_terrain,R.string.quality_geometry,R.string.quality_ambient,R.string.quality_deferred_ambient,R.string.quality_shadow};
        String[] fields=GamerProfile.qualityFields();
        for(int i=0;i<fields.length;i++){
            if(fields[i].equals("AntiPortalQuality"))addGraphicsChoice(labels[i],fields[i],new String[]{"default","low","medium","high","veryhigh","ultra"},S.list(R.string.graphics_quality_levels_default),false);
            else addGraphicsChoice(labels[i],fields[i],q,S.list(R.string.graphics_quality_levels),false);
        }
        addGraphicsToggle(R.string.graphics_hdr,"Hdr");
        addGraphicsToggle(R.string.graphics_hdr_fp32,"HdrFP32");
        addGraphicsToggle(R.string.graphics_reflection_hdr,"ReflectionHdr");
        addGraphicsSection(R.string.graphics_color_section);
        addGraphicsSlider(R.string.graphics_brightness,"Brightness");
        addGraphicsSlider(R.string.graphics_contrast,"Contrast");
        addGraphicsSlider(R.string.graphics_gamma,"GammaRamp");
        panel.addView(button(S.t(R.string.graphics_save),true,v->{
            try{act.saveGraphicsSettings(graphicsDraft);graphicsDraft=null;setStatusNotice(S.t(R.string.graphics_saved));showMain();}
            catch(Exception e){setStatusNotice(S.f(R.string.graphics_save_failed,String.valueOf(e.getMessage())));}
        }));
        panel.addView(button(S.t(R.string.btn_back),false,v->showMain()));
        if(panel.getChildCount()>1)panel.getChildAt(1).requestFocus();
    }
    private void addGraphicsSection(int label){
        TextView t=text(S.t(label),16,ACCENT,true);t.setPadding(dp(4),dp(14),dp(4),dp(4));panel.addView(t);
    }
    private void addGraphicsChoice(int label,String key,String[] values,String[] labels,boolean ignored){
        TextView caption=text(S.t(label),13,DIM,true);caption.setPadding(dp(4),dp(7),dp(4),dp(2));panel.addView(caption);
        android.widget.Spinner sp=new android.widget.Spinner(a);
        String[] shown=labels==null?values:labels;
        android.widget.ArrayAdapter<String> ad=new android.widget.ArrayAdapter<>(a,android.R.layout.simple_spinner_item,shown);
        ad.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);sp.setAdapter(ad);
        boolean grouped=key.startsWith("quality:");
        String[] groupedFields=grouped?key.substring(8).split(","):new String[0];
        String current;
        if(grouped){
            current=graphicsDraft.get(groupedFields[0],"low");
            for(String field:groupedFields)if(!current.equals(graphicsDraft.get(field,"low"))){current="custom";break;}
        }else current=key.equals("ResolutionX")?graphicsDraft.width+"x"+graphicsDraft.height:graphicsDraft.get(key,"low");
        if("WindowMode".equals(key))current=graphicsDraft.enabled("Fullscreen",true)?"fullscreen":(graphicsDraft.enabled("Borderless",false)?"borderless":"windowed");
        int idx=java.util.Arrays.asList(values).indexOf(current);sp.setSelection(Math.max(0,idx));
        sp.setOnItemSelectedListener(new android.widget.AdapterView.OnItemSelectedListener(){
            boolean initial=true;
            @Override public void onItemSelected(android.widget.AdapterView<?> parent,View view,int pos,long id){
                if(initial){initial=false;return;}
                if(key.equals("ResolutionX")){
                    int oldW=graphicsDraft.width;
                    int sx=graphicsDraft.number("SubResolutionX",oldW*3/4);
                    int scale=oldW>0?Math.max(50,Math.min(100,Math.round(100f*sx/oldW))):75;
                    String[] wh=values[pos].split("x");graphicsDraft.width=Integer.parseInt(wh[0]);graphicsDraft.height=Integer.parseInt(wh[1]);
                    graphicsDraft.put("SubResolutionX",String.valueOf(graphicsDraft.width*scale/100));
                    graphicsDraft.put("SubResolutionY",String.valueOf(graphicsDraft.height*scale/100));
                } else if(key.startsWith("quality:")){
                    if(!"custom".equals(values[pos]))for(String field:groupedFields)graphicsDraft.put(field,values[pos]);
                } else if("WindowMode".equals(key)){
                    String mode=values[pos];
                    graphicsDraft.put("Fullscreen",mode.equals("fullscreen")?"1":"0");
                    graphicsDraft.put("Borderless",mode.equals("borderless")?"1":"0");
                } else graphicsDraft.put(key,values[pos]);
            }
            @Override public void onNothingSelected(android.widget.AdapterView<?> parent){}
        });
        panel.addView(sp,new LinearLayout.LayoutParams(-1,dp(46)));
    }
    private void addWindowModeChoice(){
        addGraphicsChoice(R.string.graphics_window_mode,"WindowMode",new String[]{"fullscreen","windowed","borderless"},S.list(R.string.graphics_window_mode_levels),false);
    }
    private void addGraphicsToggle(int label,String key){
        TextView item=(TextView)button("",false,null);
        Runnable refresh=()->item.setText(S.f(R.string.setting_line,S.t(label),S.t(graphicsDraft.enabled(key,false)?R.string.graphics_on:R.string.graphics_off)));
        refresh.run();item.setOnClickListener(v->{graphicsDraft.put(key,graphicsDraft.enabled(key,false)?"0":"1");refresh.run();});panel.addView(item);
    }
    private void addSubResolutionScale(){
        TextView caption=text("",13,DIM,true);caption.setPadding(dp(4),dp(7),dp(4),0);panel.addView(caption);
        android.widget.SeekBar bar=new android.widget.SeekBar(a);bar.setMax(50);
        int sx=graphicsDraft.number("SubResolutionX",graphicsDraft.width*3/4),sy=graphicsDraft.number("SubResolutionY",graphicsDraft.height*3/4);
        int pct=graphicsDraft.width>0?Math.round(100f*sx/graphicsDraft.width):75;
        bar.setProgress(Math.max(0,Math.min(50,pct-50)));
        Runnable refresh=()->caption.setText(S.f(R.string.setting_line,S.t(R.string.graphics_subresolution_scale),(50+bar.getProgress())+"%"));
        refresh.run();bar.setOnSeekBarChangeListener(new android.widget.SeekBar.OnSeekBarChangeListener(){
            public void onProgressChanged(android.widget.SeekBar b,int p,boolean from){refresh.run();if(from){int percent=50+p;graphicsDraft.put("SubResolutionX",String.valueOf(Math.max(320,graphicsDraft.width*percent/100)));graphicsDraft.put("SubResolutionY",String.valueOf(Math.max(180,graphicsDraft.height*percent/100)));}}
            public void onStartTrackingTouch(android.widget.SeekBar b){}
            public void onStopTrackingTouch(android.widget.SeekBar b){}
        });panel.addView(bar);
    }
    private void addGraphicsSlider(int label,String key){
        TextView caption=text("",13,DIM,true);caption.setPadding(dp(4),dp(7),dp(4),0);panel.addView(caption);
        android.widget.SeekBar bar=new android.widget.SeekBar(a);bar.setMax(100);
        float raw=1f;try{raw=Float.parseFloat(graphicsDraft.get(key,"1"));}catch(Exception ignored){}
        int progress=Math.max(0,Math.min(100,Math.round((raw-0.5f)*100f)));
        bar.setProgress(progress);
        Runnable refresh=()->caption.setText(S.f(R.string.setting_line,S.t(label),String.format(java.util.Locale.US,"%.2f",0.5f+bar.getProgress()/100f)));
        refresh.run();bar.setOnSeekBarChangeListener(new android.widget.SeekBar.OnSeekBarChangeListener(){
            public void onProgressChanged(android.widget.SeekBar b,int p,boolean from){refresh.run();if(from)graphicsDraft.put(key,String.format(java.util.Locale.US,"%.2f",0.5f+p/100f));}
            public void onStartTrackingTouch(android.widget.SeekBar b){}
            public void onStopTrackingTouch(android.widget.SeekBar b){}
        });panel.addView(bar);
    }

    // ------------------------------------------------------------------ widgets
    private View button(String label, boolean primary, View.OnClickListener l) {
        TextView b = text(label, primary ? 19 : 15, TEXT, true);
        b.setTypeface(Typeface.create(Typeface.DEFAULT_BOLD, primary ? Typeface.BOLD_ITALIC : Typeface.BOLD));
        b.setLetterSpacing(0.04f);
        b.setPadding(dp(20), dp(primary ? 16 : 12), dp(20), dp(primary ? 16 : 12));
        b.setFocusable(true); b.setClickable(true);
        StateListDrawable sl = new StateListDrawable();
        GradientDrawable on = round(ACCENT, dp(10), 0);
        sl.addState(new int[] { android.R.attr.state_focused }, on);
        sl.addState(new int[] { android.R.attr.state_pressed }, on);
        sl.addState(new int[] {}, round(primary ? Color.argb(70, 255, 196, 0) : Color.argb(38, 255, 255, 255), dp(10), 0));
        b.setBackground(sl);
        b.setOnFocusChangeListener((v, f) -> {
            ((TextView) v).setTextColor(f ? Color.rgb(16, 18, 24) : TEXT);
            v.animate().scaleX(f ? 1.02f : 1f).scaleY(f ? 1.02f : 1f).setDuration(120).start();
        });
        if (l != null) b.setOnClickListener(l);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.topMargin = dp(8);
        b.setLayoutParams(lp);
        return b;
    }

    private TextView text(String s, float sp, int color, boolean bold) {
        TextView t = new TextView(a);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(color);
        if (bold) t.setTypeface(Typeface.DEFAULT_BOLD);
        return t;
    }

    private GradientDrawable round(int fill, int radius, int stroke) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(fill);
        g.setCornerRadius(radius);
        if (stroke != 0) g.setStroke(dp(1), stroke);
        return g;
    }

    private int dp(float v) { return Math.round(v * a.getResources().getDisplayMetrics().density); }

    /** Dark gradient with two diagonal accent stripes. */
    private static final class Backdrop extends View {
        private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path path = new Path();
        Backdrop(Activity a) { super(a); }
        @Override protected void onDraw(Canvas c) {
            int w = getWidth(), h = getHeight();
            p.setShader(new LinearGradient(0, 0, w, h, Color.rgb(14, 20, 34), Color.rgb(4, 6, 10), Shader.TileMode.CLAMP));
            c.drawRect(0, 0, w, h, p);
            p.setShader(new LinearGradient(0, h, w * 0.6f, 0, Color.argb(90, 255, 196, 0), Color.argb(0, 255, 196, 0), Shader.TileMode.CLAMP));
            path.reset();
            path.moveTo(w * 0.05f, h); path.lineTo(w * 0.17f, h); path.lineTo(w * 0.62f, 0); path.lineTo(w * 0.50f, 0); path.close();
            c.drawPath(path, p);
            p.setShader(new LinearGradient(0, h, w * 0.7f, 0, Color.argb(70, 0, 200, 255), Color.argb(0, 0, 200, 255), Shader.TileMode.CLAMP));
            path.reset();
            path.moveTo(w * 0.19f, h); path.lineTo(w * 0.22f, h); path.lineTo(w * 0.67f, 0); path.lineTo(w * 0.64f, 0); path.close();
            c.drawPath(path, p);
            p.setShader(null);
        }
    }
}
