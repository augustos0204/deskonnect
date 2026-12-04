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
async fn open_activity(app: AppHandle) -> Result<(), String> {
    if let Some(window) = app.get_webview_window("activity") {
        return window.set_focus().map_err(|e| e.to_string());
    }
    tauri::WebviewWindowBuilder::new(
        &app,
        "activity",
        tauri::WebviewUrl::App("activity.html".into()),
    )
    .title("Deskonnect · Atividade")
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
            start_session(app.handle().clone())?;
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
