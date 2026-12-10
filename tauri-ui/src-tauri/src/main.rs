// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

use serde::{Deserialize, Serialize};
use serde_json::Value;
use std::{
    env,
    io::Write,
    path::PathBuf,
    process::Command,
    sync::atomic::{AtomicBool, Ordering},
};
#[cfg(native_session)]
use tauri::Emitter;
use tauri::{AppHandle, Manager, State};

#[derive(Default)]
struct Controller {
    running: AtomicBool,
    quitting: AtomicBool,
    monitor_active: AtomicBool,
    selector: std::sync::Mutex<Value>,
    feedback: std::sync::Mutex<Value>,
    #[cfg(native_session)]
    feedback_deadline: std::sync::Mutex<Option<std::time::Instant>>,
}

fn core_program() -> Result<PathBuf, String> {
    let name = format!("deskonnect-core{}", env::consts::EXE_SUFFIX);
    let directory = match env::var_os("DESKONNECT_BIN_DIR") {
        Some(dir) => PathBuf::from(dir),
        None => env::current_exe()
            .map_err(|e| e.to_string())?
            .parent()
            .ok_or("Missing desktop executable directory")?
            .to_owned(),
    };
    if !directory.is_absolute() {
        return Err("DESKONNECT_BIN_DIR must be an absolute directory.".into());
    }
    let path = directory.join(name);
    if path.is_file() {
        Ok(path)
    } else {
        Err(format!(
            "Could not find {}. Install the matching Deskonnect build or set DESKONNECT_BIN_DIR.",
            path.display()
        ))
    }
}

#[derive(Deserialize, Serialize)]
#[serde(tag = "action", rename_all = "camelCase", deny_unknown_fields)]
enum DesktopAction {
    Snapshot,
    CloseWindow,
    MonitorFocus {
        monitor: Value,
    },
    ShareUser {
        enabled: bool,
    },
    Quit,
    Start {
        mode: Mode,
        host: String,
        port: u16,
    },
    Stop,
    Restart,
    SaveSource {
        original: serde_json::Map<String, Value>,
        options: serde_json::Map<String, Value>,
    },
    SaveApplication {
        original: serde_json::Map<String, Value>,
        options: serde_json::Map<String, Value>,
    },
    SaveNetwork {
        original: serde_json::Map<String, Value>,
        options: serde_json::Map<String, Value>,
    },
    RegenerateCertificate {
        bits: u16,
        original: serde_json::Map<String, Value>,
    },
    SaveDiagnostics {
        original: serde_json::Map<String, Value>,
        options: serde_json::Map<String, Value>,
    },
    ExportServer,
    SaveServerOptions {
        revision: String,
        options: serde_json::Map<String, Value>,
    },
    MoveScreen {
        id: String,
        revision: String,
        source: String,
        anchor: String,
        side: String,
    },
    #[cfg(target_os = "macos")]
    AudioSetup,
    AudioDevices,
    AudioSelect { kind: String, device: String },
    AudioApprove { session: String, kind: String, id: String, enabled: bool },
    OfferInput { enabled: bool, device: Option<u8> },
    InputDevice { enabled: bool, device: u8, #[serde(default)] local: bool, session: Option<String>, offer: Option<String> },
    GrantInput { session: String, offer: String, enabled: bool },
    RequestManager {
        id: String,
    },
    DecideManager {
        id: String,
        accept: bool,
    },
    RevokeManager {
        session: String,
    },
    SaveClientOptions {
        options: serde_json::Map<String, Value>,
    },
    ClearHistory,
    DismissLayouts {
        remember: bool,
    },
    DaemonDecision {
        choice: DaemonChoice,
    },
    DecideInvitation {
        id: String,
        accept: bool,
    },
    RenameComputer {
        name: String,
        replacement: String,
        revision: String,
        editor: String,
    },
    RemoveComputer {
        name: String,
        revision: String,
        editor: String,
    },
    ResetProfile {
        revision: String,
        editor: String,
    },
}

#[derive(Deserialize, Serialize)]
#[serde(rename_all = "lowercase")]
enum DaemonChoice {
    Retry,
    Desktop,
    Ignore,
}

#[derive(Deserialize, Serialize)]
#[serde(rename_all = "lowercase")]
enum Mode {
    Server,
    Client,
}

#[cfg(native_session)]
#[derive(Serialize, Deserialize, Clone)]
struct NativeEvent {
    #[serde(rename = "type")]
    kind: String,
    value: Value,
}

#[cfg(native_session)]
extern "C" {
    fn deskonnect_session_run(
        path: *const std::ffi::c_char,
        reset_profile: i32,
        callback: extern "C" fn(*const std::ffi::c_void, *const u8, usize),
        context: *const std::ffi::c_void,
    ) -> i32;
    fn deskonnect_session_submit(bytes: *const u8, size: usize) -> i32;
}

#[cfg(native_session)]
extern "C" fn receive_event(context: *const std::ffi::c_void, bytes: *const u8, size: usize) {
    // Both pointers remain valid for the duration of this synchronous native callback.
    let handle = unsafe { &*context.cast::<AppHandle>() };
    if let Ok(event) =
        serde_json::from_slice::<NativeEvent>(unsafe { std::slice::from_raw_parts(bytes, size) })
    {
        if event.kind == "state" {
            let active = event.value["process"] == "Started";
            handle
                .state::<Controller>()
                .monitor_active
                .store(active, Ordering::Release);
        }
        if event.kind == "screenFeedback" {
            let app = handle.clone();
            let _ = handle.run_on_main_thread(move || {
                if let Err(error) = display_feedback(&app, event.value) {
                    eprintln!("Aviso visual: {error}");
                }
            });
            return;
        }
        if event.kind == "screenSelector" {
            let app = handle.clone();
            let _ = handle.run_on_main_thread(move || {
                if let Err(error) = display_selector(&app, event.value) {
                    eprintln!("Seletor: {error}");
                }
            });
            return;
        }
        if event.kind == "window" {
            if let Some(window) = handle.get_webview_window("main") {
                match event.value.as_str() {
                    Some("show") => {
                        let _ = window.show();
                        let _ = window.set_focus();
                    }
                    Some("hide") => {
                        let _ = window.hide();
                    }
                    Some("quit") => {
                        handle
                            .state::<Controller>()
                            .quitting
                            .store(true, Ordering::Release);
                        return;
                    }
                    _ => {}
                }
            }
        } else if event.kind == "serverExport" {
            let result = handle
                .path()
                .download_dir()
                .map_err(|err| err.to_string())
                .and_then(|dir| {
                    export_config(&dir, event.value.as_str().ok_or("Configuração inválida.")?)
                        .map_err(|err| err.to_string())
                });
            let _ = handle.emit(
                "server-export-result",
                result.map(|path| path.display().to_string()),
            );
        } else {
            let _ = handle.emit("desktop-update", event);
        }
    }
}

#[cfg(native_session)]
fn start_session(handle: AppHandle) -> Result<(), Box<dyn std::error::Error>> {
    let path = std::ffi::CString::new(env::current_exe()?.to_string_lossy().as_bytes())?;
    handle
        .state::<Controller>()
        .running
        .store(true, Ordering::Release);
    std::thread::Builder::new()
        .name("desktop-session".into())
        .spawn(move || {
            let code = unsafe {
                deskonnect_session_run(
                    path.as_ptr(),
                    i32::from(
                        env::args_os()
                            .skip(1)
                            .eq([std::ffi::OsString::from("--reset")]),
                    ),
                    receive_event,
                    (&handle as *const AppHandle).cast(),
                )
            };
            handle
                .state::<Controller>()
                .running
                .store(false, Ordering::Release);
            handle.exit(code);
        })?;
    Ok(())
}

fn submit(request: &DesktopAction) -> Result<(), String> {
    let bytes = serde_json::to_vec(request).map_err(|e| e.to_string())?;
    #[cfg(native_session)]
    if unsafe { deskonnect_session_submit(bytes.as_ptr(), bytes.len()) } != 0 {
        return Ok(());
    }
    let _ = bytes;
    Err("A sessão nativa está indisponível ou ocupada.".into())
}

#[tauri::command]
fn control(controller: State<Controller>, request: DesktopAction) -> Result<(), String> {
    if !controller.running.load(Ordering::Acquire) {
        return Err("Sessão indisponível.".into());
    }
    submit(&request)
}

#[derive(Debug, Deserialize, Serialize)]
#[serde(rename_all = "camelCase")]
struct Discovery {
    schema_version: u32,
    servers: Vec<Server>,
    #[serde(default)]
    multicast_unavailable: bool,
}

#[derive(Debug, Deserialize, Serialize)]
struct Server {
    name: String,
    host: String,
    port: u16,
    product: Option<String>,
    protocol: Protocol,
    os: OperatingSystem,
    tls: bool,
}

#[derive(Debug, Deserialize, Serialize)]
#[serde(rename_all = "lowercase")]
enum Protocol {
    Barrier,
    Synergy,
}

#[derive(Debug, Deserialize, Serialize)]
#[serde(rename_all = "lowercase")]
enum OperatingSystem {
    Windows,
    Macos,
    Linux,
    Freebsd,
    Unknown,
}

fn parse_discovery(bytes: &[u8]) -> Result<Discovery, String> {
    let discovery: Discovery = serde_json::from_slice(bytes)
        .map_err(|error| format!("Invalid discovery response: {error}"))?;
    if discovery.schema_version != 1 {
        return Err(format!(
            "Unsupported discovery version {}",
            discovery.schema_version
        ));
    }
    if discovery
        .servers
        .iter()
        .any(|s| s.port == 0 || s.host.is_empty())
    {
        return Err("Missing host or TCP port in discovery response.".into());
    }
    Ok(discovery)
}

#[tauri::command]
async fn discover(known: bool) -> Result<Discovery, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let mut command = Command::new(core_program()?);
        command.args(["discover", "--json", "--lan"]);
        if known {
            command.arg("--known");
        }
        let result = command.output().map_err(|e| e.to_string())?;
        if !result.status.success() {
            let reason = String::from_utf8_lossy(&result.stderr);
            return Err(format!(
                "Discovery failed ({}) {}",
                result.status,
                reason.trim()
            ));
        }
        parse_discovery(&result.stdout)
    })
    .await
    .map_err(|e| e.to_string())?
}

// Let the controller disconnect the session before dismissing the last window.
fn request_quit(app: &AppHandle) -> bool {
    let controller = app.state::<Controller>();
    controller.running.load(Ordering::Acquire)
        && (controller.quitting.load(Ordering::Acquire) || submit(&DesktopAction::Quit).is_ok())
}

// Create exclusively so simultaneous exports and existing files are preserved.
fn export_config(directory: &std::path::Path, content: &str) -> std::io::Result<PathBuf> {
    for index in 0..1000 {
        let name = if index == 0 {
            "Deskonnect.conf".to_owned()
        } else {
            format!("Deskonnect-{index}.conf")
        };
        let path = directory.join(name);
        match std::fs::OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&path)
        {
            Ok(mut file) => {
                if let Err(error) = file
                    .write_all(content.as_bytes())
                    .and_then(|_| file.sync_all())
                {
                    drop(file);
                    let _ = std::fs::remove_file(&path);
                    return Err(error);
                }
                return Ok(path);
            }
            Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(error) => return Err(error),
        }
    }
    Err(std::io::Error::new(
        std::io::ErrorKind::AlreadyExists,
        "A pasta Downloads já contém mil exportações.",
    ))
}

#[tauri::command]
fn selector_state(controller: State<Controller>) -> Value {
    controller.selector.lock().unwrap().clone()
}

#[cfg(native_session)]
fn pointer_target(app: &AppHandle) -> Option<(tauri::Monitor, Option<(f64, f64)>)> {
    // Wayland does not expose global cursor coordinates to ordinary windows.
    #[cfg(target_os = "linux")]
    if std::env::var_os("WAYLAND_DISPLAY").is_some()
        && std::env::var("GDK_BACKEND").as_deref() != Ok("x11")
    {
        let mut monitors = app.available_monitors().ok()?;
        return if monitors.len() == 1 {
            monitors.pop().map(|m| (m, None))
        } else {
            None
        };
    }
    #[cfg(target_os = "macos")]
    let point = {
        use core_graphics::{
            event::CGEvent,
            event_source::{CGEventSource, CGEventSourceStateID},
        };
        let source = CGEventSource::new(CGEventSourceStateID::CombinedSessionState).ok()?;
        CGEvent::new(source).ok()?.location()
    };
    #[cfg(not(target_os = "macos"))]
    let point = app.cursor_position().ok()?;
    let monitor = app.monitor_from_point(point.x, point.y).ok().flatten()?;
    #[cfg(target_os = "macos")]
    let cursor = (point.x, point.y);
    #[cfg(not(target_os = "macos"))]
    let cursor = (
        point.x / monitor.scale_factor(),
        point.y / monitor.scale_factor(),
    );
    Some((monitor, Some(cursor)))
}

#[cfg(native_session)]
fn display_selector(app: &AppHandle, state: Value) -> tauri::Result<()> {
    *app.state::<Controller>().selector.lock().unwrap() = state.clone();
    let Some(window) = app.get_webview_window("selector") else {
        return Ok(());
    };
    if state["visible"] != true {
        return window.hide();
    }
    let Some((monitor, _)) = pointer_target(app) else {
        return window.hide();
    };
    #[cfg(target_os = "macos")]
    {
        window.set_position(monitor.position().to_logical::<f64>(monitor.scale_factor()))?;
        window.set_size(monitor.size().to_logical::<f64>(monitor.scale_factor()))?;
    }
    #[cfg(not(target_os = "macos"))]
    {
        window.set_position(*monitor.position())?;
        window.set_size(*monitor.size())?;
    }
    show_passive(&window)?;
    window.emit("selector-update", state)
}

#[cfg(native_session)]
fn show_passive(window: &tauri::WebviewWindow) -> tauri::Result<()> {
    window.set_ignore_cursor_events(true)?;
    #[cfg(target_os = "macos")]
    {
        use objc2_app_kit::{NSWindow, NSWindowCollectionBehavior};
        // Tauri owns this live window. Both overlays are shown on the AppKit main thread.
        let native = unsafe { &*window.ns_window()?.cast::<NSWindow>() };
        native.setCollectionBehavior(
            native.collectionBehavior() | NSWindowCollectionBehavior::FullScreenAuxiliary,
        );
        native.orderFrontRegardless();
    }
    #[cfg(not(target_os = "macos"))]
    window.show()?;
    Ok(())
}

#[tauri::command]
fn feedback_state(controller: State<Controller>) -> Value {
    controller.feedback.lock().unwrap().clone()
}

#[cfg(native_session)]
fn display_feedback(app: &AppHandle, mut state: Value) -> tauri::Result<()> {
    let Some(window) = app.get_webview_window("feedback") else {
        return Ok(());
    };
    // A crossing may already have warped the OS pointer back to the server's center.
    let contact = state["x"].as_i64().zip(state["y"].as_i64());
    let target = if state["kind"] == "crossing" {
        contact.and_then(|(x, y)| {
            let monitor = app.monitor_from_point(x as f64, y as f64).ok().flatten()?;
            #[cfg(target_os = "macos")]
            let scale = 1.0; // The core uses Core Graphics desktop points.
            #[cfg(not(target_os = "macos"))]
            let scale = monitor.scale_factor();
            Some((monitor, Some((x as f64 / scale, y as f64 / scale))))
        })
    } else {
        None
    };
    let Some((monitor, cursor)) = target.or_else(|| pointer_target(app)) else {
        return window.hide();
    };
    let scale = monitor.scale_factor();
    let origin = monitor.position().to_logical::<f64>(scale);
    let size = monitor.size().to_logical::<f64>(scale);
    let edge = state["edge"].as_str();
    let (width, height, millis) = match (state["kind"].as_str(), edge) {
        (Some("lock"), _) if state["locked"].is_boolean() => (240.0, 64.0, 1600),
        (Some("switch"), _) if state["name"].as_str().is_some_and(|s| !s.is_empty()) => {
            (240.0, 64.0, 1600)
        }
        (Some("crossing"), Some("left" | "right" | "top" | "bottom")) => (136.0, 136.0, 550),
        _ => return Ok(()),
    };
    let (cx, cy) = cursor.unwrap_or((origin.x + size.width / 2.0, origin.y + size.height / 2.0));
    let max_x = origin.x + (size.width - width).max(0.0);
    let max_y = origin.y + (size.height - height).max(0.0);
    let px = (cx - width / 2.0).clamp(origin.x, max_x);
    let py = (cy - height / 2.0).clamp(origin.y, max_y);
    let (x, y) = match (state["kind"].as_str(), edge) {
        (Some("crossing"), Some("left")) => (origin.x, py),
        (Some("crossing"), Some("right")) => (max_x, py),
        (Some("crossing"), Some("top")) => (px, origin.y),
        (Some("crossing"), Some("bottom")) => (px, max_y),
        _ => (origin.x + (size.width - width) / 2.0, origin.y + 40.0),
    };
    if state["kind"] == "crossing" {
        let along = if matches!(edge, Some("left" | "right")) {
            cy - y
        } else {
            cx - x
        };
        state["along"] = serde_json::json!(along.clamp(0.0, 136.0));
    }
    let pos = tauri::LogicalPosition::new(x, y);
    let dim = tauri::LogicalSize::new(width, height);
    #[cfg(target_os = "macos")]
    {
        window.set_size(dim)?;
        window.set_position(pos)?;
    }
    #[cfg(not(target_os = "macos"))]
    {
        window.set_position(pos.to_physical::<i32>(scale))?;
        window.set_size(dim.to_physical::<u32>(scale))?;
    }
    let controller = app.state::<Controller>();
    *controller.feedback.lock().unwrap() = state.clone();
    *controller.feedback_deadline.lock().unwrap() =
        Some(std::time::Instant::now() + std::time::Duration::from_millis(millis));
    window.emit("feedback-update", state)?;
    show_passive(&window)
}

#[cfg(native_session)]
fn watch_monitor(app: AppHandle) {
    std::thread::spawn(move || {
        let mut last = Value::Null;
        loop {
            std::thread::sleep(std::time::Duration::from_millis(400));
            let controller = app.state::<Controller>();
            if controller.quitting.load(Ordering::Acquire) {
                break;
            }
            let mut deadline = controller.feedback_deadline.lock().unwrap();
            if deadline.is_some_and(|end| end <= std::time::Instant::now()) {
                *deadline = None;
                let handle = app.clone();
                let _ = app.run_on_main_thread(move || {
                    let state = handle.state::<Controller>();
                    if state.feedback_deadline.lock().unwrap().is_none() {
                        *state.feedback.lock().unwrap() = Value::Null;
                        if let Some(window) = handle.get_webview_window("feedback") {
                            let _ = window.hide();
                        }
                    }
                });
            }
            drop(deadline);
            if !controller.monitor_active.load(Ordering::Acquire) {
                last = Value::Null;
                continue;
            }
            let monitor = pointer_target(&app).map(|(m, _)| serde_json::json!({
                "name": m.name(), "x": m.position().x, "y": m.position().y,
                "width": m.size().width, "height": m.size().height, "scale": m.scale_factor()
            })).unwrap_or_else(|| serde_json::json!({}));
            if last != monitor
                && submit(&DesktopAction::MonitorFocus {
                    monitor: monitor.clone(),
                })
                .is_ok()
            {
                last = monitor;
            }
        }
    });
}

#[tauri::command]
async fn open_activity(app: AppHandle) -> Result<(), String> {
    if let Some(window) = app.get_webview_window("activity") {
        return window.set_focus().map_err(|e| e.to_string());
    }
    tauri::WebviewWindowBuilder::new(
        &app,
        "activity",
        tauri::WebviewUrl::App("activity.html".into()),
    )
    .title("Deskonnect")
    .inner_size(720., 440.)
    .build()
    .map(|_| ())
    .map_err(|e| e.to_string())
}

#[tauri::command]
fn help_topic(topic: &str) -> Result<&'static str, String> {
    match topic {
        "configuration" => Ok(include_str!("../../../docs/Configuration.md")),
        "issues" => Ok(include_str!("../../../docs/Issues.md")),
        "security" => Ok(include_str!("../../../docs/Security.md")),
        _ => Err("Guia desconhecido.".into()),
    }
}

fn install_tray(app: &AppHandle) -> tauri::Result<()> {
    use tauri::menu::{Menu, MenuItem};
    let show = MenuItem::with_id(app, "show", "Mostrar", true, None::<&str>)?;
    let quit = MenuItem::with_id(app, "quit", "Sair", true, None::<&str>)?;
    let menu = Menu::with_items(app, &[&show, &quit])?;
    let mut tray = tauri::tray::TrayIconBuilder::with_id("desktop")
        .tooltip("Deskonnect")
        .menu(&menu);
    if let Some(icon) = app.default_window_icon() {
        tray = tray.icon(icon.clone());
    }
    tray.on_menu_event(|app, event| match event.id().as_ref() {
        "show" => {
            if let Some(window) = app.get_webview_window("main") {
                let _ = window.show();
                let _ = window.unminimize();
                let _ = window.set_focus();
            }
        }
        "quit" => {
            if !request_quit(app) {
                app.exit(0);
            }
        }
        _ => {}
    })
    .build(app)?;
    Ok(())
}

fn main() {
    tauri::Builder::default()
        .manage(Controller::default())
        .setup(|app| {
            #[cfg(native_session)]
            {
                start_session(app.handle().clone())?;
                watch_monitor(app.handle().clone());
            }
            if let Err(error) = install_tray(app.handle()) {
                eprintln!("Bandeja indisponível: {error}");
            }
            Ok(())
        })
        .on_window_event(|window, event| {
            if let tauri::WindowEvent::CloseRequested { api, .. } = event {
                if window.label() == "main" {
                    let app = window.app_handle();
                    let handled = if app.tray_by_id("desktop").is_some() {
                        submit(&DesktopAction::CloseWindow).is_ok()
                    } else {
                        request_quit(app)
                    };
                    if handled {
                        api.prevent_close();
                    }
                }
            }
        })
        .invoke_handler(tauri::generate_handler![
            control,
            discover,
            open_activity,
            selector_state,
            feedback_state,
            help_topic
        ])
        .build(tauri::generate_context!())
        .expect("Deskonnect desktop initialization failed")
        .run(|app, event| {
            if let tauri::RunEvent::ExitRequested {
                code: None, api, ..
            } = &event
            {
                if request_quit(app) {
                    api.prevent_exit();
                }
            }
        });
}

#[cfg(test)]
mod tests {
    use super::*;
    #[cfg(target_os = "macos")]
    #[test]
    fn audio_setup_reaches_native_session_with_the_ui_action_name() {
        let payload = serde_json::json!({"action": "audioSetup"});
        let request: DesktopAction = serde_json::from_value(payload.clone()).unwrap();
        assert!(matches!(request, DesktopAction::AudioSetup));
        assert_eq!(serde_json::to_value(request).unwrap(), payload);
    }

    #[test]
    fn export_preserves_earlier_configurations() {
        let dir = env::temp_dir().join(format!(
            "deskonnect-export-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        std::fs::create_dir(&dir).unwrap();
        let first = export_config(&dir, "first").unwrap();
        let second = export_config(&dir, "second").unwrap();
        assert_ne!(first, second);
        assert_eq!(std::fs::read_to_string(first).unwrap(), "first");
        assert_eq!(std::fs::read_to_string(second).unwrap(), "second");
        std::fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn discovery_contract_preserves_scoped_ipv6_and_unknown_os() {
        let sample = br#"{"schemaVersion":1,"servers":[{"name":"Office","host":"fe80::1%en0","port":24800,"protocol":"synergy","os":"unknown","tls":true}]}"#;
        let data = parse_discovery(sample).unwrap();
        assert_eq!(data.servers[0].host, "fe80::1%en0");
        assert!(data.servers[0].tls);
        assert!(data.servers[0].product.is_none());
        let tagged = String::from_utf8_lossy(sample)
            .replace("\"Office\"", "\"Office\",\"product\":\"deskonnect\"");
        assert_eq!(
            parse_discovery(tagged.as_bytes()).unwrap().servers[0]
                .product
                .as_deref(),
            Some("deskonnect")
        );
        assert!(parse_discovery(br#"{"schemaVersion":2,"servers":[]}"#).is_err());
    }
}
