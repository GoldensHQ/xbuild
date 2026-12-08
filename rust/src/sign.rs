use std::ffi::{CStr, c_char, c_int};
use std::fs;
use std::io::Cursor;
use std::path::Path;

use apple_codesign::cli::certificate_source::{KeySource, P12SigningKey};
use apple_codesign::{BundleSigner, SettingsScope, SigningSettings};
use cryptographic_message_syntax::SignedData;

fn as_str<'a>(ptr: *const c_char) -> Option<&'a str> {
    if ptr.is_null() {
        return None;
    }
    unsafe { CStr::from_ptr(ptr) }.to_str().ok()
}

fn write_err(err: *mut c_char, errlen: usize, message: &str) {
    if err.is_null() || errlen == 0 {
        return;
    }
    let bytes = message.as_bytes();
    let n = bytes.len().min(errlen - 1);
    unsafe {
        std::ptr::copy_nonoverlapping(bytes.as_ptr() as *const c_char, err, n);
        *err.add(n) = 0;
    }
}

/// Extracts the Entitlements dictionary from a provisioning profile as XML.
///
/// A `.mobileprovision` file is a CMS SignedData whose payload is the profile
/// plist. We deliberately parse the CMS container instead of scanning for the
/// `<?xml` marker so a malformed profile is rejected rather than misread.
fn profile_entitlements(profile_path: &Path) -> Result<String, String> {
    let data = fs::read(profile_path)
        .map_err(|e| format!("could not read {}: {e}", profile_path.display()))?;
    let signed = SignedData::parse_ber(&data)
        .map_err(|e| format!("{} is not a provisioning profile: {e}", profile_path.display()))?;
    let content = signed
        .signed_content()
        .ok_or_else(|| format!("{} has no signed payload", profile_path.display()))?;

    let value: plist::Value = plist::Value::from_reader(Cursor::new(content))
        .map_err(|e| format!("could not parse the profile plist: {e}"))?;
    let dictionary = value
        .as_dictionary()
        .ok_or_else(|| "provisioning profile payload is not a dictionary".to_string())?;
    let entitlements = dictionary
        .get("Entitlements")
        .ok_or_else(|| "provisioning profile has no Entitlements dictionary".to_string())?;

    let mut xml = Vec::new();
    entitlements
        .to_writer_xml(&mut xml)
        .map_err(|e| format!("could not serialize entitlements: {e}"))?;
    String::from_utf8(xml).map_err(|e| format!("entitlements are not valid UTF-8: {e}"))
}

fn sign_bundle(
    app_path: &Path,
    p12_path: &Path,
    password: &str,
    profile_path: Option<&Path>,
) -> Result<(), String> {
    if !app_path.is_dir() {
        return Err(format!("{} is not an .app directory", app_path.display()));
    }

    let source = P12SigningKey {
        path: Some(p12_path.to_path_buf()),
        password: Some(password.to_string()),
        password_path: None,
    };
    let certificates = source
        .resolve_certificates()
        .map_err(|e| format!("could not open {}: {e}", p12_path.display()))?;
    let key = certificates
        .private_key()
        .map_err(|e| format!("no usable private key in {}: {e}", p12_path.display()))?;
    let certificate = certificates
        .certs
        .first()
        .cloned()
        .ok_or_else(|| format!("{} contains no signing certificate", p12_path.display()))?;

    let mut settings = SigningSettings::default();
    settings.set_signing_key(key, certificate);
    // Registers the Apple CA chain when the certificate is Apple-issued, and
    // derives the team id / designated requirement the way codesign does.
    settings.chain_apple_certificates();
    settings.set_team_id_from_signing_certificate();
    settings.set_auto_designated_requirement(SettingsScope::Main);

    if let Some(profile) = profile_path {
        let entitlements = profile_entitlements(profile)?;
        settings
            .set_entitlements_xml(SettingsScope::Main, entitlements)
            .map_err(|e| format!("could not apply profile entitlements: {e}"))?;

        let embedded = app_path.join("embedded.mobileprovision");
        fs::copy(profile, &embedded)
            .map_err(|e| format!("could not embed {}: {e}", profile.display()))?;
    }

    let signer = BundleSigner::new_from_path(app_path)
        .map_err(|e| format!("could not read {}: {e}", app_path.display()))?;
    signer
        .write_signed_bundle(app_path, &settings)
        .map_err(|e| format!("signing {} failed: {e}", app_path.display()))?;
    Ok(())
}

/// Signs an .app bundle with a P12 identity, optionally embedding and applying
/// a provisioning profile. Returns 0 on success.
#[no_mangle]
pub extern "C" fn xbuild_app_sign(
    app_path: *const c_char,
    p12_path: *const c_char,
    password: *const c_char,
    profile_path: *const c_char,
    err: *mut c_char,
    errlen: usize,
) -> c_int {
    let (Some(app_path), Some(p12_path)) = (as_str(app_path), as_str(p12_path)) else {
        write_err(err, errlen, "missing .app path or .p12 identity");
        return -1;
    };
    if app_path.is_empty() || p12_path.is_empty() {
        write_err(err, errlen, "missing .app path or .p12 identity");
        return -1;
    }
    let password = as_str(password).unwrap_or("");
    if password.is_empty() {
        write_err(err, errlen, "the .p12 password is required");
        return -1;
    }
    let profile = as_str(profile_path).filter(|value| !value.is_empty());

    let result = sign_bundle(
        Path::new(app_path),
        Path::new(p12_path),
        password,
        profile.map(Path::new),
    );
    match result {
        Ok(()) => 0,
        Err(message) => {
            write_err(err, errlen, &message);
            -2
        }
    }
}
