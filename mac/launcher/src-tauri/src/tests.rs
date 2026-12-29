use super::*;

fn tmp(tag: &str) -> PathBuf {
    let d = std::env::temp_dir().join(format!("des-launcher-{tag}-{}", std::process::id()));
    let _ = fs::remove_dir_all(&d);
    fs::create_dir_all(&d).unwrap();
    d.canonicalize().unwrap()
}

fn all_features() -> Features {
    FEATURE_MARKERS.iter().map(|m| m.to_string()).collect()
}

fn env_of(s: &Settings, input: &InputEnv, features: &Features) -> BTreeMap<String, String> {
    let mut e: BTreeMap<String, String> = launch_env(s, None, input, features).into_iter().collect();
    // native Linux names its default picture shape (play_mode tests linux_aspect itself)
    if platform::OS == platform::Os::Linux && e.get("DES_ASPECT").is_some_and(|v| v == "letterbox") {
        e.remove("DES_ASPECT");
    }
    // and the window: play.sh's own default is full screen on a Steam Deck
    if platform::OS == platform::Os::Linux && e.get("DES_FULLSCREEN").is_some_and(|v| v == "0") {
        e.remove("DES_FULLSCREEN");
    }
    e
}

#[test]
fn base64_matches_rfc4648() {
    assert_eq!(base64(b""), "");
    assert_eq!(base64(b"f"), "Zg==");
    assert_eq!(base64(b"foobar"), "Zm9vYmFy");
}

#[test]
fn env_lines() {
    let v = parse_env_lines("# c\nA=1\nexport B=\"x y\"\nbad key=2\n\nC=");
    assert_eq!(v, vec![("A".into(), "1".into()), ("B".into(), "x y".into()), ("C".into(), "".into())]);
}

#[test]
fn builds_and_argv() {
    let root = tmp("builds");
    let b = resolve_builds(&root);
    let need = if platform::window_file().is_some() { 4 } else { 3 };
    assert!(!b.ok && b.missing.len() == need && b.rebuild_sh.is_none());
    assert!(launch_argv(&Settings::default(), &b).is_err());
    let bd = platform::build_dir();
    let mut files = vec![format!("{bd}/{}", platform::game_file())];
    files.extend(platform::window_file().map(|w| format!("{bd}/{w}")));
    files.extend([ELF_REL.to_string(), platform::play_script().to_string(), platform::rebuild_script().to_string()]);
    for f in files {
        let p = root.join(f);
        fs::create_dir_all(p.parent().unwrap()).unwrap();
        fs::write(p, b"x").unwrap();
    }
    let b = resolve_builds(&root);
    assert!(b.ok, "{:?}", b.missing);
    assert!(b.rebuild_sh.is_some());
    let mut st = Settings { keep_awake: false, ..Default::default() };
    let play = s(&root.join(platform::play_script()));
    let want: Vec<String> = match platform::OS {
        platform::Os::Mac => vec!["/bin/sh".into(), play],
        platform::Os::Linux => vec!["/bin/bash".into(), play],
        platform::Os::Windows => vec!["cmd".into(), "/d".into(), "/c".into(), play],
    };
    assert_eq!(launch_argv(&st, &b).unwrap(), want);
    st.keep_awake = true;
    let argv = launch_argv(&st, &b).unwrap();
    if platform::OS == platform::Os::Mac && Path::new("/usr/bin/caffeinate").is_file() {
        assert_eq!(&argv[..2], ["/usr/bin/caffeinate", "-i"]);
    }
    fs::remove_dir_all(&root).unwrap();
}

#[test]
fn a_checkout_is_recognised() {
    let root = tmp("checkout");
    assert!(!is_port_checkout(&root));
    let play = root.join(platform::play_script());
    fs::create_dir_all(play.parent().unwrap()).unwrap();
    fs::create_dir_all(root.join("setup")).unwrap();
    fs::write(root.join("setup/setup.py"), "").unwrap();
    fs::write(&play, "#!/bin/sh\n# another game's\n").unwrap();
    assert!(!is_port_checkout(&root), "a play script that is not this port's");
    fs::write(&play, "BIN=\"$D/port/build/DemonsSoulsRecomp\"\n").unwrap();
    assert!(is_port_checkout(&root));
    // the repository the launcher is built from
    let own = own_repo().expect("mac/launcher sits in the port's checkout");
    assert!(own.join(platform::play_script()).is_file());
    fs::remove_dir_all(&root).unwrap();
}

#[test]
fn game_files_from_the_extracted_disc() {
    let root = tmp("game");
    assert!(game_info(Some(&root)).root.is_none());
    let g = root.join("game/PS3_GAME");
    fs::create_dir_all(&g).unwrap();
    let sfo = |id: &str| {
        saves::psf_write(&[
            saves::PsfEntry { key: "APP_VER".into(), fmt: saves::PSF_UTF8, data: b"01.00\0".to_vec(), max_len: 8 },
            saves::PsfEntry { key: "TITLE".into(), fmt: saves::PSF_UTF8, data: b"Demon's Souls\0".to_vec(), max_len: 128 },
            saves::PsfEntry { key: "TITLE_ID".into(), fmt: saves::PSF_UTF8, data: format!("{id}\0").into_bytes(), max_len: 16 },
        ])
    };
    fs::write(g.join("PARAM.SFO"), sfo("BLUS30443")).unwrap();
    fs::write(g.join("ICON0.PNG"), b"png").unwrap();
    let i = game_info(Some(&root));
    assert!(i.ours && !i.extracted && i.title == "Demon's Souls" && i.app_ver == "01.00");
    fs::write(root.join("game/.extracted"), "/x/Demon's Souls (USA).iso\n").unwrap();
    let i = game_info(Some(&root));
    assert!(i.extracted);
    assert_eq!(i.image.as_deref(), Some("/x/Demon's Souls (USA).iso"));
    assert_eq!(game_art(Some(&root)).0, Some(g.join("ICON0.PNG")));
    assert!(game_art(Some(&root)).1.is_none());
    // Europe, Asia and Japan are this game too; another title is not
    fs::write(g.join("PARAM.SFO"), sfo("BLES00932")).unwrap();
    assert!(game_info(Some(&root)).ours);
    fs::write(g.join("PARAM.SFO"), sfo("BLUS30187")).unwrap();
    assert!(!game_info(Some(&root)).ours);
    fs::remove_dir_all(&root).unwrap();
}

/// With the default settings Play adds nothing: the environment is mac/play.sh's own.
#[test]
fn defaults_are_play_sh() {
    assert!(env_of(&Settings::default(), &InputEnv::default(), &all_features()).is_empty());
}

#[test]
fn launch_env_maps_the_settings() {
    let st = Settings {
        fps: "30".into(),
        movies: false,
        char_name: "  Ostrava ".into(),
        skip_intro: true,
        window_size: "1920x1080".into(),
        game_lang: "pt-BR".into(),
        aa: "smaa".into(),
        sharpen: 0.35,
        aniso: 16,
        gamma_override: true,
        gamma: 1.1,
        vibrance: -0.25,
        contrast: 1.2,
        input_mode: "controller".into(),
        mouse_sens: 1.5,
        mouse_invert_y: true,
        rumble_strength: 150,
        audio_mute: true,
        show_fps: true,
        verbose_log: true,
        pad_log: true,
        stall_sample_ms: 300,
        ffmpeg_avcodec: "/opt/x/libavcodec.62.dylib".into(),
        extra_env: "PS3_GAMEDATA_ROOT=/elsewhere\nDES_FPS=60".into(),
        ..Default::default()
    };
    let input = InputEnv { path: Some("/data/input.toml".into()), has_mouse_section: false };
    let v = launch_env(&st, None, &input, &all_features());
    let e: BTreeMap<String, String> = v.iter().cloned().collect();
    for (k, want) in [
        ("DES_MOVIES", "0"),
        ("DES_NAME", "Ostrava"),
        ("DES_SKIP_INTRO", "1"),
        ("DES_LOG", "1"),
        ("PS3_AA", "smaa"),
        ("PS3_SHARPEN", "0.35"),
        ("PS3_ANISO", "16"),
        ("PS3_DISPLAY_GAMMA", "1.10"),
        ("PS3_VIBRANCE", "-0.25"),
        ("PS3_CONTRAST", "1.20"),
        ("PS3_INPUT_MAP", "/data/input.toml"),
        ("PS3_INPUT_MODE", "controller"),
        ("PS3_MOUSE_SENS", "1.50"),
        ("PS3_MOUSE_INVERT_Y", "1"),
        ("PS3_RUMBLE_STRENGTH", "150"),
        ("AUDIO_MUTE", "1"),
        ("PS3RECOMP_METAL_FPS", "1"),
        ("PS3_PAD_LOG", "1"),
        ("PS3_STALL_SAMPLE", "300"),
        ("PS3_GAMEDATA_ROOT", "/elsewhere"),
    ] {
        assert_eq!(e.get(k).map(String::as_str), Some(want), "{k}");
    }
    // Linux and Windows go through translations.py's list (language_env)
    assert_eq!(e.get("PS3_LANG").map(String::as_str), (platform::OS != platform::Os::Linux).then_some("pt-BR"));
    // DES_SIZE: the Mac window host's --size, the game's own window on Linux (Windows: from launcher.ini)
    assert_eq!(e.get("DES_SIZE").is_some(), platform::OS != platform::Os::Windows);
    // the movies are off, so their libraries are not passed; the extra variables come last
    assert!(!e.contains_key("PS3RECOMP_FFMPEG_AVCODEC"));
    assert_eq!(v.iter().filter(|(k, _)| k == "DES_FPS").map(|(_, v)| v.as_str()).collect::<Vec<_>>(), ["30", "60"]);
    // movies on: the chosen library
    let e = env_of(&Settings { ffmpeg_avcodec: "/opt/x/libavcodec.62.dylib".into(), ..Default::default() }, &InputEnv::default(), &all_features());
    assert_eq!(e["PS3RECOMP_FFMPEG_AVCODEC"], "/opt/x/libavcodec.62.dylib");
}

/// A file with a [mouse] section (mac/input.toml has one): every mouse setting is passed, so the
/// launcher's win over the file's.
#[test]
fn mouse_settings_win_over_the_file() {
    let e = env_of(&Settings::default(), &InputEnv { path: None, has_mouse_section: true }, &all_features());
    for (k, v) in [("PS3_MOUSE", "1"), ("PS3_MOUSE_SENS", "1.00"), ("PS3_MOUSE_INVERT_Y", "0"), ("PS3_MOUSE_INVERT_X", "0"), ("PS3_MOUSE_DEADZONE", "30"), ("PS3_MOUSE_CAPTURE", "1")] {
        assert_eq!(e[k], v, "{k}");
    }
    assert!(!e.contains_key("PS3_INPUT_MAP"), "no launcher file: play.sh's mac/input.toml");
    let e = env_of(&Settings { mouse: false, ..Default::default() }, &InputEnv { path: None, has_mouse_section: true }, &all_features());
    assert_eq!(e["PS3_MOUSE"], "0");
    assert!(!e.contains_key("PS3_MOUSE_SENS"));
}

#[test]
fn values_that_change_nothing_or_are_invalid_stay_out() {
    let st = Settings {
        fps: "50".into(),
        char_name: "a name far longer than sixteen".into(),
        window_size: "1280x720".into(),
        game_lang: "pt;rm -rf".into(),
        aa: "msaa".into(),
        aniso: 1,
        vibrance: 0.001,
        contrast: 1.001,
        ..Default::default()
    };
    assert!(env_of(&st, &InputEnv::default(), &all_features()).is_empty());
    assert!(env_of(&Settings { window_size: "10x10".into(), ..Default::default() }, &InputEnv::default(), &all_features()).is_empty());
    assert!(valid_name("Slayer\n").is_some() && valid_name("bad\u{7}").is_none() && valid_name("   ").is_none());
}

/// A build without a feature gets none of its variables; play.sh's own always go.
#[test]
fn features_gate_the_build_variables() {
    let st = Settings { aa: "smaa".into(), vibrance: 0.5, skip_intro: true, fps: "30".into(), audio_mute: true, ..Default::default() };
    let none = Features::new();
    let e = env_of(&st, &InputEnv::default(), &none);
    assert_eq!(e.keys().map(String::as_str).collect::<Vec<_>>(), ["DES_FPS"]);
    let mut f: Features = ["PS3_AA", "PS3_VIBRANCE"].iter().map(|m| m.to_string()).collect();
    assert!(!env_of(&st, &InputEnv::default(), &f).contains_key("PS3_AA"), "SMAA needs the build to have it");
    f.insert("smaa".into());
    assert_eq!(env_of(&st, &InputEnv::default(), &f)["PS3_AA"], "smaa");
    assert_eq!(env_of(&Settings { aa: "fxaa".into(), ..Default::default() }, &InputEnv::default(), &f)["PS3_AA"], "fxaa");
}

#[test]
fn old_settings_files_still_load() {
    let st: Settings = serde_json::from_str(r#"{"uiLang":"en","aa":"fxaa","somethingGone":1}"#).unwrap();
    assert_eq!(st.ui_lang, "en");
    assert_eq!(st.aa, "fxaa");
    assert!(st.movies && st.keep_awake && st.fps == "60" && st.save_backups_keep == 10 && (st.contrast - 1.0).abs() < 1e-6);
}

#[test]
fn the_play_pages_open_sections_are_kept_and_change_no_game_setting() {
    // an older launcher.json has no uiOpen: every folded section starts closed
    let st: Settings = serde_json::from_str(r#"{"uiLang":"en"}"#).unwrap();
    assert!(st.ui_open.is_empty());
    // no choice of language yet: the page takes the system's
    assert_eq!(serde_json::from_str::<Settings>("{}").unwrap().ui_lang, "");
    assert!(start_script("pt-BR").contains(r#""lang":"pt-BR""#) && start_script("").contains(std::env::consts::OS));
    let st: Settings = serde_json::from_str(r#"{"uiOpen":["more-trouble","more-mods"]}"#).unwrap();
    assert_eq!(st.ui_open, ["more-trouble", "more-mods"]);
    let back = serde_json::to_value(&st).unwrap();
    assert_eq!(back["uiOpen"], serde_json::json!(["more-trouble", "more-mods"]));
    // the game's environment is the same open or closed
    let none = Features::new();
    assert_eq!(env_of(&st, &InputEnv::default(), &none), env_of(&Settings::default(), &InputEnv::default(), &none));
}

#[test]
fn another_systems_choices_become_this_ones() {
    use platform::Os;
    // macOS's own fullscreen, saved by an earlier build that offered it everywhere: borderless elsewhere
    let mut s = Settings { window_mode: "fullscreen".into(), fps: "unlimited".into(), ..Settings::default() };
    for_this_os(&mut s, Os::Windows);
    assert_eq!((s.window_mode.as_str(), s.fps.as_str()), ("borderless", "unlimited"));
    let mut s = Settings { window_mode: "fullscreen".into(), fps: "50".into(), ..Settings::default() };
    for_this_os(&mut s, Os::Mac);
    assert_eq!((s.window_mode.as_str(), s.fps.as_str()), ("fullscreen", "60"), "the Windows-only rates are 60 on the Mac");
    let mut s = Settings { window_mode: "fullscreen".into(), fps: "30".into(), ..Settings::default() };
    for_this_os(&mut s, Os::Linux);
    assert_eq!((s.window_mode.as_str(), s.fps.as_str()), ("borderless", "30"));
    // the game plays the same: DES_FULLSCREEN for both off the Mac
    let none = Features::new();
    let fs_env = env_of(&Settings { window_mode: "borderless".into(), ..Settings::default() }, &InputEnv::default(), &none);
    if platform::OS != Os::Mac {
        assert_eq!(fs_env.get("DES_FULLSCREEN").map(String::as_str), Some("1"));
    }
}

#[test]
fn input_map_starts_from_the_ports_layout() {
    let d = tmp("input");
    let base = d.join("mac/input.toml");
    fs::create_dir_all(base.parent().unwrap()).unwrap();
    fs::write(&base, "[keyboard]\ncross = \"E\"\n[mouse]\ncamera = true\ncapture = true\n").unwrap();
    let p = d.join("data/input.toml");
    let mut b = Bindings::default();
    b.keyboard.insert("cross".into(), vec!["Space".into()]);
    b.mouse_buttons.insert("r1".into(), vec!["Left".into()]);
    write_input_map(&p, Some(&base), b.clone()).unwrap();
    let text = fs::read_to_string(&p).unwrap();
    assert!(text.starts_with("# Demon's Souls recomp: controls"));
    let f = input_map::parse(&text);
    assert_eq!(f.bindings, b);
    assert!(f.has_mouse_section && f.other.contains("camera = true"), "the port's [mouse] is kept");
    // the port's file is not touched
    assert!(fs::read_to_string(&base).unwrap().contains("cross = \"E\""));
    // the next save keeps the launcher's own file's sections
    fs::write(&p, format!("{text}\n[future]\nx = 1\n")).unwrap();
    b.keyboard.insert("r1".into(), vec!["F".into()]);
    write_input_map(&p, Some(&base), b.clone()).unwrap();
    let f = input_map::parse(&fs::read_to_string(&p).unwrap());
    assert_eq!(f.bindings.keyboard["r1"], vec!["F"]);
    assert!(f.other.contains("[future]"));
    b.keyboard.insert("cross".into(), vec!["Q\"\n[x]".into()]);
    assert!(write_input_map(&p, Some(&base), b).is_err());
    // the real layout parses and has its [mouse]
    let real = input_map::parse(&fs::read_to_string(own_repo().unwrap().join("mac/input.toml")).unwrap());
    assert_eq!(real.bindings.keyboard["cross"], vec!["E"]);
    assert_eq!(real.bindings.mouse_buttons["r1"], vec!["Left"]);
    assert!(real.has_mouse_section);
    fs::remove_dir_all(&d).unwrap();
}

#[test]
fn feature_markers_in_a_build() {
    let d = tmp("features");
    let exe = d.join("game");
    fs::write(&exe, b"\x7fELF junk\0PS3_INPUT_MAP\0more PS3_STALL_SAMPLE=%s\0 PS3_STALL_SAMPLE\0 PS3_AA_X\0XPS3_LANG\0smaa\0").unwrap();
    let b = Builds { eboot: Some(s(&exe)), ..Default::default() };
    let cache = Mutex::new(FeatureCache::new());
    let file = d.join("data/build-features.json");
    assert_eq!(build_features_in(&b, &cache, &file), vec!["PS3_INPUT_MAP".to_string(), "PS3_STALL_SAMPLE".to_string(), "smaa".to_string()]);
    assert_eq!(build_features_in(&b, &cache, &file).len(), 3, "from the cache");
    assert!(fs::read_to_string(&file).unwrap().contains("PS3_INPUT_MAP"));
    assert_eq!(build_features_in(&b, &Mutex::new(FeatureCache::new()), &file).len(), 3);
    assert!(build_features_in(&Builds::default(), &cache, &file).is_empty());
    // PS3_MOUSE is not found in its longer names
    let mut found = Features::new();
    markers_in(b"\0PS3_DISPLAY_GAMMA\0PS3_MOUSE_SENS\0", &mut found);
    assert_eq!(found.into_iter().collect::<Vec<_>>(), ["PS3_DISPLAY_GAMMA", "PS3_MOUSE_SENS"]);
    // a name across two of the pieces the file is read in
    let exe2 = d.join("big");
    let mut big = vec![1u8; (8 << 20) - 5];
    big.extend_from_slice(b"\0AUDIO_MUTE\0");
    big.extend_from_slice(&[1u8; 4096]);
    fs::write(&exe2, &big).unwrap();
    assert!(scan_markers(&exe2).contains("AUDIO_MUTE"));
    fs::remove_dir_all(&d).unwrap();
}

/// The marker list against the real build, when it is there:
/// `cargo test -- --ignored real_build --nocapture`.
#[test]
#[ignore]
fn real_build_features() {
    let exe = own_repo().unwrap().join(platform::build_dir()).join(platform::game_file());
    let t = std::time::Instant::now();
    let found = scan_markers(&exe);
    println!("{:.1} s: {found:?}", t.elapsed().as_secs_f64());
    println!("not in the build: {:?}", FEATURE_MARKERS.iter().filter(|m| !found.contains(**m)).collect::<Vec<_>>());
    for m in ["PS3_AA", "PS3_INPUT_MAP", "AUDIO_MUTE", "DES_SKIP_INTRO", "PS3RECOMP_METAL_FPS"] {
        assert!(found.contains(m), "{m}");
    }
}

#[test]
fn window_sizes() {
    assert!(valid_window_size("1280x720"));
    assert!(valid_window_size("2560x1440"));
    assert!(!valid_window_size(""));
    assert!(!valid_window_size("10x10"));
    assert!(!valid_window_size("1280x720x1"));
}

#[test]
fn rebuild_script_steps() {
    let rb = platform::rebuild_script();
    assert_eq!(rebuild_script(&[]), format!("set -e\nexec /bin/zsh {rb} deps venv decrypt toolkit lift build\n"));
    assert_eq!(rebuild_script(&["build".into()]), format!("set -e\nexec /bin/zsh {rb} deps venv build\n"));
    assert_eq!(rebuild_steps(&["lift".into(), "toolkit".into()]), vec!["deps", "venv", "toolkit", "lift"]);
    // every step the launcher offers is one the system's script has (mac/rebuild.sh, linux/native/build.sh)
    if platform::OS != platform::Os::Windows {
        let sh = fs::read_to_string(own_repo().unwrap().join(rb)).unwrap();
        for s in STEPS {
            assert!(sh.contains(&format!("{s})")), "{s}");
        }
    }
}

#[test]
fn saves_live_under_gamedata() {
    let st = Settings { port_dir: "/port".into(), ..Default::default() };
    let l = locations(&st).unwrap();
    assert_eq!(l.port_savedata, PathBuf::from("/port/gamedata/dev_hdd0/home/00000001/savedata"));
    let st = Settings { port_dir: "/port".into(), extra_env: "PS3_GAMEDATA_ROOT=/g".into(), ..Default::default() };
    assert_eq!(locations(&st).unwrap().port_savedata, PathBuf::from("/g/dev_hdd0/home/00000001/savedata"));
    let cache = msl_cache_dir(&Settings { port_dir: "/port".into(), ..Default::default() }).unwrap();
    if platform::OS == platform::Os::Linux {
        assert!(cache.ends_with("demons-souls-recomp/spirv"), "play.sh's own: {}", cache.display());
        let moved = Settings { extra_env: "PS3RECOMP_SPIRV_CACHE=/x/spirv".into(), ..Default::default() };
        assert_eq!(msl_cache_dir(&moved), Some(PathBuf::from("/x/spirv")));
    } else {
        assert_eq!(cache, PathBuf::from("/port/cache/msl"));
    }
}

#[test]
fn trophy_language() {
    assert_eq!(trophy_lang(&Settings::default()), "en");
    assert_eq!(trophy_lang(&Settings { ui_lang: "pt-BR".into(), ..Default::default() }), "pt");
    assert_eq!(trophy_lang(&Settings { game_lang: "FR".into(), ..Default::default() }), "fr");
}

#[test]
fn reveal_never_opens_an_app_bundle() {
    let tmp = std::env::temp_dir().join(format!("des-reveal-{}", std::process::id()));
    let app = tmp.join("Some.app");
    std::fs::create_dir_all(&app).unwrap();
    let (t, select) = crate::reveal_target(&app.join("missing/file.txt")).unwrap();
    assert_eq!(t, app);
    assert!(select);
    let (_, select) = crate::reveal_target(&app).unwrap();
    assert!(select);
    let (t, select) = crate::reveal_target(&tmp.join("nope.log")).unwrap();
    assert_eq!(t, tmp);
    assert!(!select);
    assert!(crate::reveal_target(std::path::Path::new("relative/path")).is_err());
    std::fs::remove_dir_all(&tmp).unwrap();
}

#[test]
fn window_picture_and_mods_reach_the_environment() {
    let port = tmp("icon");
    let icon = port.join("game/PS3_GAME/ICON0.PNG");
    fs::create_dir_all(icon.parent().unwrap()).unwrap();
    fs::write(&icon, b"png").unwrap();
    let st = Settings {
        window_mode: "borderless".into(),
        display: "DELL U2720Q".into(),
        vsync: false,
        res_scale: "1.5".into(),
        upscale: "metalfx".into(),
        vignette: 0.3,
        grain: 0.1,
        lut_path: "/x/lut.png".into(),
        lut_preset: "film".into(),
        lut_strength: 0.5,
        mods: vec!["HD UI".into(), "a,b".into(), "Warm".into()],
        mods_dump: true,
        ..Default::default()
    };
    let e: BTreeMap<String, String> = launch_env(&st, Some(&port), &InputEnv::default(), &all_features()).into_iter().collect();
    for (k, v) in [
        ("PS3_DISPLAY", "DELL U2720Q"),
        ("PS3_VSYNC", "0"),
        ("DES_RES_SCALE", "1.5"),
        ("PS3_UPSCALE", "metalfx"),
        ("PS3_VIGNETTE", "0.30"),
        ("PS3_GRAIN", "0.10"),
        ("PS3_LUT", "/x/lut.png"),
        ("PS3_LUT_PRESET", "film"),
        ("PS3_LUT_STRENGTH", "0.50"),
        ("PS3_MODS", "HD UI,Warm"),
    ] {
        assert_eq!(e.get(k).map(String::as_str), Some(v), "{k}");
    }
    // borderless: the Metal host's PS3_WINDOW_MODE on macOS, PLAY.bat's / play.sh's DES_FULLSCREEN elsewhere
    if platform::OS == platform::Os::Mac {
        assert_eq!(e["PS3_WINDOW_MODE"], "borderless");
    } else {
        assert_eq!(e["DES_FULLSCREEN"], "1");
    }
    assert_eq!(e["PS3_WINDOW_ICON"], s(&icon), "the file: play.sh sets no PS3_VFS_ROOT for \"game\"");
    assert!(e["PS3_MODS_DIR"].replace('\\', "/").ends_with("demons-souls-recomp/mods"));
    assert!(e["PS3_MODS_DUMP"].replace('\\', "/").ends_with("demons-souls-recomp/texture-dump"));
    assert!(!e.contains_key("PS3_WINDOW_SIZE"), "the size stays DES_SIZE");
    // the defaults pass nothing but the icon, and nothing without the game files
    let mut e: BTreeMap<String, String> = launch_env(&Settings::default(), Some(&port), &InputEnv::default(), &all_features()).into_iter().collect();
    if platform::OS == platform::Os::Linux {
        assert_eq!(e.remove("DES_ASPECT").as_deref(), Some("letterbox"));
        assert_eq!(e.remove("DES_FULLSCREEN").as_deref(), Some("0"));
    }
    assert_eq!(e.keys().map(String::as_str).collect::<Vec<_>>(), ["PS3_WINDOW_ICON"]);
    assert!(env_of(&Settings::default(), &InputEnv::default(), &all_features()).is_empty());
    // values that change nothing stay out
    let st = Settings { res_scale: "1".into(), window_mode: "windowed".into(), lut_strength: 0.5, lut_preset: "sepia".into(), ..Default::default() };
    assert!(env_of(&st, &InputEnv::default(), &all_features()).is_empty());
    assert_eq!(res_scale_value("3.1").as_deref(), Some("3"));
    assert_eq!(res_scale_value("5"), None);
    fs::remove_dir_all(&port).unwrap();
}

#[test]
fn screen_names() {
    assert_eq!(parse_screens("[\"Built-in Retina Display\",\"DELL U2720Q\"]\n"), vec!["Built-in Retina Display", "DELL U2720Q"]);
    assert!(parse_screens("oops").is_empty());
}

/// Game > Play mode: the game copy, boss rush, co-op and the port's gameplay options.
#[test]
fn play_mode_reaches_the_environment() {
    let f = Features::new();
    let env = |s: &Settings| -> BTreeMap<String, String> { launch_env(s, None, &InputEnv::default(), &f).into_iter().collect() };
    let base = env(&Settings::default());
    for k in ["DES_GAME", "DES_BOSS_RUSH", "DES_BR_SOULS", "DES_RANDOM", "DES_RANDOM_HP", "DES_COOP", "DES_COOP_JOIN", "DES_GOD", "DES_EASY", "DES_OMNIROLL", "DES_MANA_REGEN"] {
        assert!(!base.contains_key(k), "{k} with the defaults");
    }
    let mut s = Settings { game_copy: "game_remaster".into(), god_mode: true, omniroll: true, coop: "join".into(), coop_join: " amber-tiger-lake-moon ".into(), ..Default::default() };
    let e = env(&s);
    assert_eq!(e["DES_GAME"], "game_remaster");
    assert_eq!(e["DES_GOD"], "1");
    assert_eq!(e["DES_OMNIROLL"], "1");
    assert_eq!(e["DES_COOP"], "join");
    assert_eq!(e["DES_COOP_JOIN"], "amber-tiger-lake-moon");
    // boss rush: its own copy, the souls, and no co-op
    s.game_copy = "bossrush".into();
    s.br_souls = "5".into();
    let e = env(&s);
    assert_eq!(e["DES_BOSS_RUSH"], "1");
    assert_eq!(e["DES_BR_SOULS"], "5");
    assert!(!e.contains_key("DES_GAME") && !e.contains_key("DES_COOP"));
    // the Randomiser: its mode, the enemies' HP only with enemies, and no co-op
    s.random_hp = "own".into();
    for (copy, mode, hp) in [("random", "items", None), ("random_enemies", "enemies", Some("own")), ("random_both", "both", Some("own"))] {
        s.game_copy = copy.into();
        let e = env(&s);
        assert_eq!(e["DES_RANDOM"], mode);
        assert_eq!(e.get("DES_RANDOM_HP").map(String::as_str), hp);
        assert!(!e.contains_key("DES_GAME") && !e.contains_key("DES_COOP") && !e.contains_key("DES_BOSS_RUSH"));
    }
}

/// What the game's Settings menu turned on does not reach boss rush and co-op; the launcher's own choice does.
#[test]
fn the_menus_gameplay_options_stay_out_of_boss_rush() {
    let f = Features::new();
    let env = |s: &Settings| -> BTreeMap<String, String> { launch_env(s, None, &InputEnv::default(), &f).into_iter().collect() };
    let mut s = Settings { god_mode: true, easy_mode: true, menu_play: vec!["godMode".into()], ..Default::default() };
    assert!(env(&s).contains_key("DES_GOD"));
    s.coop = "host".into();
    assert!(!env(&s).contains_key("DES_GOD") && env(&s).contains_key("DES_EASY"));
    s.game_copy = "random".into(); // no co-op with it
    assert!(env(&s).contains_key("DES_GOD"));
    s.game_copy = "bossrush".into();
    assert!(!env(&s).contains_key("DES_GOD") && env(&s).contains_key("DES_EASY"));
    // Windows: launcher.ini has the choice, launcher.json where it came from
    let d = std::env::temp_dir().join(format!("ds-winmenu-{}", std::process::id()));
    let _ = fs::remove_dir_all(&d);
    fs::create_dir_all(&d).unwrap();
    // no co-op line: the settings' co-op is played (launcher_ini fill_missing)
    for (game, coop, held) in [(0, "coop=0\r\n", false), (0, "", true), (3, "coop=0\r\n", true)] {
        fs::write(d.join("launcher.ini"), format!("[launcher]\r\ngame={game}\r\n{coop}god_mode=1\r\neasy_mode=1\r\n")).unwrap();
        let (e, cleared) = windows_play_env(&s, &d, Vec::new()).unwrap();
        assert_eq!(e.iter().any(|(k, _)| k == "DES_GOD"), !held);
        assert_eq!(cleared.iter().any(|k| k == "DES_GOD"), held);
        assert!(e.contains(&("DES_EASY".to_string(), "1".to_string())));
    }
    fs::remove_dir_all(&d).unwrap();
}

#[test]
fn linux_picture_shape_names_letterbox() {
    let mut s = Settings::default();
    assert_eq!(linux_aspect(&s, false).as_deref(), Some("letterbox"));
    assert_eq!(linux_aspect(&s, true), None);
    s.aspect = "crop".into();
    assert_eq!(linux_aspect(&s, false).as_deref(), Some("crop"));
    s.aspect = String::new();
    s.extra_env = "PS3RECOMP_VK_LETTERBOX=0".into();
    assert_eq!(linux_aspect(&s, false), None);
}

#[test]
fn moved_kit_is_followed() {
    let root = tmp("moved");
    let dest = root.join("there");
    fs::create_dir_all(&dest).unwrap();
    fs::write(root.join("MOVED_TO.txt"), format!("\u{feff}{}\\\r\n", dest.display())).unwrap();
    assert_eq!(moved_to(&root), Some(dest.clone()));
    fs::write(root.join("MOVED_TO.txt"), "/nowhere/at/all\n").unwrap();
    assert_eq!(moved_to(&root), None);
    assert_eq!(moved_to(&dest), None);
    fs::remove_dir_all(&root).unwrap();
}

#[test]
fn play_tells_play_bat_the_build_was_checked() {
    let e: BTreeMap<&str, &str> = play_base_env(true).into_iter().collect();
    assert_eq!(e["DES_LAUNCHER"], "1");
    if platform::OS == platform::Os::Windows {
        assert_eq!(e["DES_BUILD_CHECKED"], "1");
    }
}

/// Windows Play: launcher.ini's choices win, the classic's clears are cleared, and what the ini
/// does not cover (texture packs here) stays.
#[test]
fn windows_play_takes_the_ini() {
    let d = std::env::temp_dir().join(format!("ds-winplay-{}", std::process::id()));
    let _ = fs::remove_dir_all(&d);
    fs::create_dir_all(&d).unwrap();
    fs::write(d.join("launcher.ini"), "[launcher]\r\nfps=2\r\nmovies=0\r\nextra=FOO=1\r\n").unwrap();
    let s = Settings { extra_env: "FOO=1".into(), ..Default::default() };
    let tauri = vec![("DES_MOVIES".to_string(), "1".to_string()), ("PS3_MODS".to_string(), "a".to_string()), ("FOO".to_string(), "1".to_string()), ("PS3_LANG".to_string(), "de".to_string())];
    let (env, cleared) = windows_play_env(&s, &d, tauri).unwrap();
    let e: BTreeMap<String, String> = env.into_iter().collect();
    assert_eq!(e["DES_FPS"], "50");
    assert_eq!(e["DES_MOVIES"], "0");
    assert_eq!(e["PS3_MODS"], "a");
    assert_eq!(e["FOO"], "1");
    assert_eq!(e["DES_LAUNCHER"], "1");
    assert!(cleared.contains(&"PS3_LANG".to_string()) && !e.contains_key("PS3_LANG"));
    assert!(cleared.contains(&"LD_RES_SCALE".to_string()));
}

#[test]
fn plain_path_drops_verbatim_prefix() {
    use std::path::PathBuf;
    assert_eq!(plain_path(PathBuf::from(r"\\?\C:\Games\DS")), PathBuf::from(r"C:\Games\DS"));
    assert_eq!(plain_path(PathBuf::from(r"\\?\UNC\srv\share\DS")), PathBuf::from(r"\\srv\share\DS"));
    assert_eq!(plain_path(PathBuf::from(r"C:\Games\DS")), PathBuf::from(r"C:\Games\DS"));
}

#[test]
fn true_shape_and_mod_menu_are_us_disc_only() {
    let features: Features = ["DES_SCREEN", "DES_MODMENU"].iter().map(|s| s.to_string()).collect();
    let mut s = Settings { screen_shape: "4:3".into(), mod_menu: true, ..Default::default() };
    let names = |v: Vec<(String, String)>| v.into_iter().map(|(k, v)| format!("{k}={v}")).collect::<Vec<_>>();
    assert_eq!(names(us_only_env(&s, &features, true, true)), ["DES_SCREEN=4:3", "DES_MODMENU=1"]);
    assert!(us_only_env(&s, &features, false, false).is_empty(), "another release");
    assert!(us_only_env(&s, &Features::new(), true, true).is_empty(), "a build without them");
    s.coop = "host".into();
    s.screen_shape = "3:2".into();
    assert!(us_only_env(&s, &features, true, true).is_empty(), "co-op; a shape the list does not have");
    s.coop = "off".into();
    s.game_copy = "bossrush".into();
    assert!(us_only_env(&s, &features, true, true).is_empty(), "boss rush");
    assert!(us_only_env(&Settings::default(), &features, true, true).is_empty());
}

/// launcher.ini's choices clear DES_RANDOM_RUN; the Run box's choice must still reach the game.
#[test]
fn windows_play_keeps_the_run_choice() {
    let d = std::env::temp_dir().join(format!("ds-winrun-{}", std::process::id()));
    let _ = fs::remove_dir_all(&d);
    fs::create_dir_all(&d).unwrap();
    fs::write(d.join("launcher.ini"), "[launcher]\r\ngame=4\r\n").unwrap();
    let s = Settings { game_copy: "random_both".into(), ..Default::default() };
    let (mut env, mut cleared) = windows_play_env(&s, &d, Vec::new()).unwrap();
    assert!(cleared.contains(&"DES_RANDOM_RUN".to_string()));
    add_run_env(&s, Some(2), &mut env, &mut cleared);
    assert!(env.contains(&("DES_RANDOM_RUN".to_string(), "2".to_string())));
    assert!(!cleared.contains(&"DES_RANDOM_RUN".to_string()));
    // the ini's extra settings win over the Run box
    fs::write(d.join("launcher.ini"), "[launcher]\r\ngame=4\r\nextra=DES_RANDOM_RUN=7\r\n").unwrap();
    let (mut env, mut cleared) = windows_play_env(&s, &d, Vec::new()).unwrap();
    add_run_env(&s, Some(2), &mut env, &mut cleared);
    let runs: Vec<&str> = env.iter().filter(|(k, _)| k == "DES_RANDOM_RUN").map(|(_, v)| v.as_str()).collect();
    assert_eq!(runs, ["7"]);
    fs::remove_dir_all(&d).unwrap();
}

#[test]
fn the_randomiser_run_goes_with_play_only() {
    let mut s = Settings { game_copy: "random_both".into(), ..Settings::default() };
    assert_eq!(run_env(&s, Some(3)), Some(("DES_RANDOM_RUN".into(), "3".into())));
    for bad in [None, Some(0), Some(10000)] {
        assert_eq!(run_env(&s, bad), None);
    }
    s.extra_env = "DES_RANDOM_RUN=7".into();
    assert_eq!(run_env(&s, Some(3)), None);
    s.extra_env.clear();
    s.game_copy = "bossrush".into();
    assert_eq!(run_env(&s, Some(3)), None);
}

#[test]
fn saves_follow_the_game_choice() {
    let port = std::env::temp_dir().join(format!("ds-saveroot-{}", std::process::id()));
    fs::create_dir_all(port.join("random/runs/3/gamedata")).unwrap();
    fs::write(port.join("random/last.txt"), "3").unwrap();
    let mut s = Settings::default();
    assert_eq!(save_root(&s, &port, None), (String::new(), port.join("gamedata")));
    s.game_copy = "bossrush".into();
    assert_eq!(save_root(&s, &port, None).1, port.join("bossrush").join("gamedata"));
    s.game_copy = "random".into();
    assert_eq!(save_root(&s, &port, None), ("-random-3".into(), port.join("random").join("runs").join("3").join("gamedata")));
    assert_eq!(save_root(&s, &port, Some(4)).0, "-random-4");
    s.game_copy = "game".into();
    s.coop = "host".into();
    assert_eq!(save_root(&s, &port, None).1, port.join("gamedata"));
    fs::create_dir_all(port.join("coop/gamedata")).unwrap();
    assert_eq!(save_root(&s, &port, None).0, "-coop");
    let _ = fs::remove_dir_all(&port);
}

#[test]
fn a_new_randomiser_run_has_no_saves_to_write_into() {
    let port = std::env::temp_dir().join(format!("ds-unplayed-{}", std::process::id()));
    let _ = fs::remove_dir_all(&port);
    fs::create_dir_all(port.join("random/runs/3")).unwrap();
    let mut s = Settings::default();
    assert_eq!(run_in_use(&s, &port, Some(4)), None);
    assert!(!unplayed_run(&s, &port, Some(4)));
    s.game_copy = "random".into();
    assert_eq!(run_in_use(&s, &port, None), Some(3));
    assert!(!unplayed_run(&s, &port, Some(3)));
    assert!(unplayed_run(&s, &port, Some(4)));
    // the older version's single folder belongs to one run (the first free number), not to every new one
    let old = port.join("random").join("gamedata");
    fs::create_dir_all(old.join("dev_hdd0")).unwrap();
    assert_eq!(save_root(&s, &port, Some(1)).1, old);
    assert!(!unplayed_run(&s, &port, Some(1)));
    assert_eq!(save_root(&s, &port, Some(4)).1, port.join("random/runs/4").join("gamedata"));
    assert!(unplayed_run(&s, &port, Some(4)));
    let _ = fs::remove_dir_all(&port);
}

/// What native Linux adds to the shared options (play.sh and the game read them).
#[cfg(target_os = "linux")]
#[test]
fn linux_only_options() {
    let st = Settings { fps: "unlimited".into(), shadow_scale: true, async_shaders: false, gpu_clock: "auto".into(), window_mode: "borderless".into(), ..Default::default() };
    let e = env_of(&st, &InputEnv::default(), &all_features());
    for (k, v) in [("DES_FPS", "unlimited"), ("LD_RES_SCALE_SHADOW", "1"), ("DES_ASYNC_SHADERS", "0"), ("DES_GPU_CLOCK", "auto"), ("DES_FULLSCREEN", "1")] {
        assert_eq!(e.get(k).map(String::as_str), Some(v), "{k}");
    }
    let bad = Settings { gpu_clock: "9999; x".into(), ..Default::default() };
    assert!(env_of(&bad, &InputEnv::default(), &all_features()).is_empty());
    let mut s = Settings { fps: "unlimited".into(), ..Default::default() };
    for_this_os(&mut s, platform::Os::Linux);
    assert_eq!(s.fps, "unlimited");
    // the game's own thread name, which pgrep -x sees
    assert_eq!(platform::game_process(), "ppu main");
}

/// By hand, on a kit that is built: the rebuild as Updates starts it, from inside the AppImage's environment
/// (its AppRun's variables set, APPDIR too, DES_ROOT = the kit). build.sh must see none of it and succeed.
#[cfg(target_os = "linux")]
#[test]
#[ignore]
fn a_rebuild_from_the_appimage() {
    let appdir = std::env::var("APPDIR").expect("APPDIR");
    let root = PathBuf::from(std::env::var("DES_ROOT").expect("DES_ROOT"));
    assert!(std::env::vars().any(|(k, v)| k == "LD_LIBRARY_PATH" && v.contains(&appdir)), "not the AppImage's environment");
    let mut cmd = rebuild_command(&root, &["build".to_string()], None);
    let child = cmd.current_dir(&root).env("PATH", tool_path()).env_remove("DES_ROOT").stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::piped()).spawn().unwrap();
    thread::sleep(std::time::Duration::from_millis(700));
    let proc = PathBuf::from(format!("/proc/{}", child.id()));
    let what = String::from_utf8_lossy(&fs::read(proc.join("cmdline")).unwrap()).replace('\0', " ");
    let env = String::from_utf8_lossy(&fs::read(proc.join("environ")).unwrap()).into_owned();
    println!("{what}");
    assert!(what.contains("build.sh"));
    let left: Vec<&str> = env.split('\0').filter(|v| v.contains(&appdir) || v.starts_with("LD_LIBRARY_PATH=") || v.starts_with("GTK_THEME=")).collect();
    let out = child.wait_with_output().unwrap();
    println!("{}{}", String::from_utf8_lossy(&out.stdout), String::from_utf8_lossy(&out.stderr));
    assert!(left.is_empty(), "{left:?}");
    assert!(out.status.success());
}

/// The language install's progress comes from the movie frames in its temporary folder.
#[test]
fn language_progress() {
    let d = std::env::temp_dir().join(format!("des_langprog_{}", std::process::id()));
    let _ = fs::remove_dir_all(&d);
    assert_eq!(movie_frames(&d), 0);
    fs::create_dir_all(d.join("tmpabc/frames")).unwrap();
    fs::create_dir_all(d.join("des_arabic_x/MENU")).unwrap();
    for n in ["f0001.png", "f0002.png", "note.txt"] {
        fs::write(d.join("tmpabc/frames").join(n), "").unwrap();
    }
    assert_eq!(movie_frames(&d), 2);
    fs::remove_dir_all(&d).unwrap();
    assert!(language_fraction(0, 300) < language_fraction(1, 300));
    assert!((language_fraction(150, 300) - 0.495).abs() < 1e-9);
    assert!(language_fraction(400, 300) < 1.0);
    let root = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../../..");
    assert_eq!(movie_frame_total(&root), 300);
    assert_eq!(movie_frame_total(Path::new("/nowhere")), 300);
}
