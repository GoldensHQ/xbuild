// Secret storage backed by the freedesktop.org Secret Service API
// (org.freedesktop.secrets), implemented by GNOME Keyring, KWallet and
// KeePassXC on Linux. Items are stored in the default collection with
// `application`, `service` and `account` attributes, the same fields the
// macOS keychain backend uses.

use secret_service::blocking::{Item, SecretService};
use secret_service::EncryptionType;
use std::collections::HashMap;

const APPLICATION: &str = "xbuild";

fn attributes<'a>(service: &'a str, account: &'a str) -> HashMap<&'a str, &'a str> {
    HashMap::from([
        ("application", APPLICATION),
        ("service", service),
        ("account", account),
    ])
}

fn connect() -> Result<SecretService<'static>, String> {
    SecretService::connect(EncryptionType::Dh).map_err(|e| e.to_string())
}

fn first_item<'a>(result: &'a secret_service::SearchItemsResult<Item<'a>>) -> Option<&'a Item<'a>> {
    result
        .unlocked
        .first()
        .or_else(|| result.locked.first())
}

pub fn store(service: &str, account: &str, secret: &str) -> Result<(), String> {
    let ss = connect()?;
    let collection = ss.get_default_collection().map_err(|e| e.to_string())?;
    let _ = collection.unlock();
    collection
        .create_item(
            &format!("xbuild: {service}/{account}"),
            attributes(service, account),
            secret.as_bytes(),
            true,
            "text/plain",
        )
        .map(|_| ())
        .map_err(|e| e.to_string())
}

pub fn load(service: &str, account: &str) -> Result<String, String> {
    let ss = connect()?;
    let result = ss
        .search_items(attributes(service, account))
        .map_err(|e| e.to_string())?;
    let item = first_item(&result).ok_or_else(|| "secret not found".to_string())?;
    if item.is_locked().unwrap_or(false) {
        item.unlock().map_err(|e| e.to_string())?;
    }
    let secret = item.get_secret().map_err(|e| e.to_string())?;
    String::from_utf8(secret).map_err(|e| e.to_string())
}

pub fn delete(service: &str, account: &str) -> Result<(), String> {
    let ss = connect()?;
    let result = ss
        .search_items(attributes(service, account))
        .map_err(|e| e.to_string())?;
    let mut found = false;
    for item in result.unlocked.iter().chain(result.locked.iter()) {
        found = true;
        item.delete().map_err(|e| e.to_string())?;
    }
    if found {
        Ok(())
    } else {
        Err("secret not found".to_string())
    }
}

/// Whether a session bus is present, so the Secret Service can be reached.
pub fn available() -> bool {
    std::env::var_os("DBUS_SESSION_BUS_ADDRESS").is_some()
}
