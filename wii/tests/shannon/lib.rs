// Lets fake_spotify.py use librespot's own cipher, so the Wii's copy is checked
// against the original.
use shannon::Shannon;
use std::slice::{from_raw_parts, from_raw_parts_mut};

#[no_mangle]
pub unsafe extern "C" fn shannon_run(
    key: *const u8, nonce: u32, data: *mut u8, len: usize, first: usize, decrypt: bool, mac: *mut u8,
) {
    let mut cipher = Shannon::new(from_raw_parts(key, 32));
    cipher.nonce_u32(nonce);
    let (head, body) = from_raw_parts_mut(data, len).split_at_mut(first);
    for part in [head, body] {
        if decrypt { cipher.decrypt(part) } else { cipher.encrypt(part) }
    }
    cipher.finish(from_raw_parts_mut(mac, 4));
}
