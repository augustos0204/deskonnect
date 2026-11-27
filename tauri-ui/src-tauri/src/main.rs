// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

use serde::{Deserialize, Serialize};
use serde_json::Value;
use std::{
    env,
    io::{BufRead, BufReader, Write},
    path::PathBuf,
    process::{Child, Command, Stdio},
    sync::{
        atomic::{AtomicBool, Ordering},
        Mutex,
    },
    thread,
};
use tauri::{AppHandle, Emitter, Manager, State};

#[derive(Default)]
struct Controller {
    child: Mutex<Option<Child>>,
    close_to_tray: AtomicBool,
    quitting: AtomicBool,
}

fn program(gui: bool) -> Result<PathBuf, String> {
    let name = if gui && cfg!(target_os = "macos") {
        "Deskonnect"
    } else if gui {
        "deskonnect"
    } else {
        "deskonnect-core"
    };
    let name = format!("{}{}", name, env::consts::EXE_SUFFIX);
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
    Quit,
    Start { mode: Mode, host: String, port: u16 },
    Stop,
    Restart,
    Settings,
    Topology,
    ClientOptions,
    Fingerprint,
    Advanced,
    Activity,
    Help,
}

#[derive(Deserialize, Serialize)]
#[serde(rename_all = "lowercase")]
enum Mode {
    Server,
    Client,
}

#[derive(Serialize, Deserialize, Clone)]
struct NativeEvent {
    #[serde(rename = "type")]
    kind: String,
    value: Value,
}

fn ensure_controller(app: &AppHandle, child: &mut Option<Child>) -> Result<(), String> {
    if let Some(existing) = child {
        if existing.try_wait().map_err(|e| e.to_string())?.is_none() {
            return Ok(());
        }
    }
    let mut bridge = Command::new(program(true)?)
        .arg("--tauri-bridge")
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .spawn()
        .map_err(|e| format!("Could not open Deskonnect controls: {e}"))?;
    let output = bridge.stdout.take().ok_or("Missing controller output")?;
    let handle = app.clone();
    thread::spawn(move || {
        for line in BufReader::new(output).lines().map_while(Result::ok) {
            if let Ok(event) = serde_json::from_str::<NativeEvent>(&line) {
                if event.kind == "state" {
                    let enabled = event.value["closeToTray"].as_bool().unwrap_or(false);
                    if !enabled {
                        if let Some(window) = handle.get_webview_window("main") {
                            let _ = window.show();
                        }
                    }
                    handle
                        .state::<Controller>()
                        .close_to_tray
                        .store(enabled, Ordering::Relaxed);
                }
                if event.kind == "anchor" {
                    if let Some(window) = handle.get_webview_window("main") {
                        if let (Ok(size), Ok(scale)) = (window.outer_size(), window.scale_factor())
                        {
                            let size = size.to_logical::<f64>(scale);
                            let n = |key: &str| event.value[key].as_f64().unwrap_or_default();
                            let x = (n("x") - size.width / 2.0)
                                .clamp(n("left"), (n("right") - size.width).max(n("left")));
                            let y = if n("bottom") < (n("minY") + n("maxY")) / 2.0 {
                                n("bottom") + 4.0
                            } else {
                                n("top") - size.height - 4.0
                            };
                            let y = y.clamp(n("minY"), (n("maxY") - size.height).max(n("minY")));
                            let _ = window.set_position(tauri::LogicalPosition::new(x, y));
                        }
                    }
                    continue;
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
                                handle.exit(0);
                                return;
                            }
                            _ => {}
                        }
                    }
                } else {
                    let _ = handle.emit("desktop-update", event);
                }
            }
        }
        if handle
            .state::<Controller>()
            .quitting
            .load(Ordering::Relaxed)
        {
            handle.exit(0);
            return;
        }
        handle
            .state::<Controller>()
            .close_to_tray
            .store(false, Ordering::Relaxed);
        if let Some(window) = handle.get_webview_window("main") {
            let _ = window.show();
        }
        let _ = handle.emit("desktop-closed", ());
    });
    *child = Some(bridge);
    Ok(())
}

#[tauri::command]
fn control(
    app: AppHandle,
    controller: State<Controller>,
    request: DesktopAction,
) -> Result<(), String> {
    let mut child = controller.child.lock().map_err(|e| e.to_string())?;
    if let Err(error) = ensure_controller(&app, &mut child) {
        if let Some(window) = app.get_webview_window("main") {
            let _ = window.show();
        }
        return Err(error);
    }
    let input = child
        .as_mut()
        .and_then(|child| child.stdin.as_mut())
        .ok_or("Controller is closed")?;
    let mut message = serde_json::to_vec(&request).map_err(|e| e.to_string())?;
    message.push(b'\n');
    input.write_all(&message).map_err(|e| e.to_string())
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
        let mut command = Command::new(program(false)?);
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
    let Ok(mut guard) = controller.child.lock() else {
        return false;
    };
    let Some(child) = guard.as_mut() else {
        return false;
    };
    if !matches!(child.try_wait(), Ok(None)) {
        return false;
    }
    controller.quitting.store(true, Ordering::Relaxed);
    child
        .stdin
        .as_mut()
        .is_some_and(|input| input.write_all(b"{\"action\":\"quit\"}\n").is_ok())
}

fn main() {
    tauri::Builder::default()
        .manage(Controller::default())
        .setup(|app| {
            #[cfg(target_os = "macos")]
            app.set_activation_policy(tauri::ActivationPolicy::Accessory);
            // Keep startup failures reachable even when the webview or controller could not initialize.
            let handle = app.handle().clone();
            thread::spawn(move || {
                thread::sleep(std::time::Duration::from_secs(6));
                if !handle
                    .state::<Controller>()
                    .close_to_tray
                    .load(Ordering::Relaxed)
                {
                    if let Some(panel) = handle.get_webview_window("main") {
                        let _ = panel.show();
                    }
                }
            });
            Ok(())
        })
        .on_window_event(|window, event| {
            if let tauri::WindowEvent::CloseRequested { api, .. } = event {
                if request_quit(window.app_handle()) {
                    api.prevent_close();
                }
            }
        })
        .invoke_handler(tauri::generate_handler![control, discover])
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
            if let tauri::RunEvent::Exit = event {
                if let Ok(mut child) = app.state::<Controller>().child.lock() {
                    if let Some(mut bridge) = child.take() {
                        // EOF asks the controller to shut down its managed desktop core cleanly.
                        drop(bridge.stdin.take());
                        thread::spawn(move || {
                            let _ = bridge.wait();
                        });
                    }
                }
            }
        });
}

#[cfg(test)]
mod tests {
    use super::*;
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
