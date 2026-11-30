use std::env;
use std::fs;
use std::path::Path;
use std::process::ExitCode;

mod bink;
mod pacing;

#[derive(Debug, PartialEq, Eq)]
struct FrameStats {
    width: usize,
    height: usize,
    nonblack: usize,
    rgb_hash: u64,
}

fn inspect_bmp(data: &[u8]) -> Result<FrameStats, &'static str> {
    if data.len() < 54 || &data[..2] != b"BM" {
        return Err("invalid BMP header");
    }
    let word = |offset| u16::from_le_bytes([data[offset], data[offset + 1]]);
    let dword = |offset| {
        u32::from_le_bytes([
            data[offset],
            data[offset + 1],
            data[offset + 2],
            data[offset + 3],
        ])
    };
    let width = dword(18) as i32;
    let height = dword(22) as i32;
    let pixel_offset = dword(10) as usize;
    if dword(14) < 40 || pixel_offset < 14usize.saturating_add(dword(14) as usize) {
        return Err("invalid DIB size or pixel offset");
    }
    if width <= 0 || height == 0 || word(26) != 1 || word(28) != 24 || dword(30) != 0 {
        return Err("expected an uncompressed 24-bit BMP");
    }
    let bottom_up = height > 0;
    let width = width as usize;
    let height = height.unsigned_abs() as usize;
    let row_bytes = width.checked_mul(3).ok_or("row overflow")?;
    let stride = row_bytes.checked_add(3).ok_or("stride overflow")? & !3;
    let end = stride
        .checked_mul(height)
        .and_then(|size| pixel_offset.checked_add(size))
        .ok_or("image size overflow")?;
    let pixels = data.get(pixel_offset..end).ok_or("truncated pixels")?;
    let mut stats = FrameStats {
        width,
        height,
        nonblack: 0,
        rgb_hash: 0xcbf29ce484222325,
    };
    for y in 0..height {
        let y = if bottom_up { height - 1 - y } else { y };
        let row = &pixels[y * stride..y * stride + row_bytes];
        for bgr in row.chunks_exact(3) {
            stats.nonblack += usize::from(bgr != [0, 0, 0]);
            for channel in bgr.iter().rev() {
                stats.rgb_hash ^= u64::from(*channel);
                stats.rgb_hash = stats.rgb_hash.wrapping_mul(0x100000001b3);
            }
        }
    }
    Ok(stats)
}

fn inspect_capture(dir: &Path) -> Result<(), Box<dyn std::error::Error>> {
    let manifest = fs::read_to_string(dir.join("manifest.txt"))?;
    let header = manifest.lines().next().ok_or("empty manifest")?;
    let mut surfaces = vec![dir.join("backbuffer.bmp")];
    for entry in fs::read_dir(dir)? {
        let path = entry?.path();
        if path.extension().is_some_and(|ext| ext == "bmp")
            && path.file_name().is_some_and(|name| name.to_string_lossy().starts_with("rt_"))
        {
            surfaces.push(path);
        }
    }
    surfaces.sort();
    println!("{} {header}", dir.display());
    for file in surfaces {
        let stats = inspect_bmp(&fs::read(&file)?)
            .map_err(|err| format!("{}: {err}", file.display()))?;
        println!(
            "  {} {}x{} nonblack={}/{} rgb_fnv1a64={:016x}",
            file.file_name().ok_or("missing filename")?.to_string_lossy(),
            stats.width,
            stats.height,
            stats.nonblack,
            stats.width * stats.height,
            stats.rgb_hash
        );
    }
    Ok(())
}

fn main() -> ExitCode {
    let mut captures = env::args_os().skip(1).peekable();
    if captures.peek().is_some_and(|arg| arg == "bink") {
        captures.next();
        if let (Some(path), None) = (captures.next(), captures.next()) {
            return match bink::run(Path::new(&path)) {
                Ok(()) => ExitCode::SUCCESS,
                Err(error) => {
                    eprintln!("{error}");
                    ExitCode::FAILURE
                }
            };
        }
        eprintln!("Usage: ps3-harness bink <stderr.log>");
        return ExitCode::FAILURE;
    }
    if captures.peek().is_some_and(|arg| arg == "pacing") {
        captures.next();
        let path = captures.next();
        let minimum = captures.next().and_then(|arg| arg.to_str()?.parse().ok());
        if let (Some(path), Some(minimum), None) = (path, minimum, captures.next()) {
            return match pacing::run(Path::new(&path), minimum) {
                Ok(()) => ExitCode::SUCCESS,
                Err(error) => {
                    eprintln!("{error}");
                    ExitCode::FAILURE
                }
            };
        }
        eprintln!("Usage: ps3-harness pacing <present.csv> <minimum_draws>");
        return ExitCode::FAILURE;
    }
    if captures.peek().is_none() {
        eprintln!("Usage: ps3-harness <rsxcap/frame_NN> [...]");
        return ExitCode::FAILURE;
    }
    for capture in captures {
        if let Err(error) = inspect_capture(Path::new(&capture)) {
            eprintln!("{}: {error}", Path::new(&capture).display());
            return ExitCode::FAILURE;
        }
    }
    ExitCode::SUCCESS
}

#[cfg(test)]
mod tests {
    use super::*;

    fn bmp(height: i32, rows: [[u8; 4]; 2]) -> Vec<u8> {
        let mut image = vec![0; 54];
        image[..2].copy_from_slice(b"BM");
        image[10..14].copy_from_slice(&54u32.to_le_bytes());
        image[14..18].copy_from_slice(&40u32.to_le_bytes());
        image[18..22].copy_from_slice(&1u32.to_le_bytes());
        image[22..26].copy_from_slice(&height.to_le_bytes());
        image[26..28].copy_from_slice(&1u16.to_le_bytes());
        image[28..30].copy_from_slice(&24u16.to_le_bytes());
        image.extend(rows.into_iter().flatten());
        image
    }

    #[test]
    fn normalizes_orientation_and_ignores_padding() {
        let first = inspect_bmp(&bmp(2, [[0, 0, 0, 55], [5, 7, 9, 66]])).unwrap();
        let second = inspect_bmp(&bmp(-2, [[5, 7, 9, 0], [0, 0, 0, 0]])).unwrap();
        assert_eq!(first, second);
        assert_eq!(first.nonblack, 1);
    }

    #[test]
    fn rejects_truncated_pixels() {
        let image = bmp(2, [[0; 4]; 2]);
        assert_eq!(inspect_bmp(&image[..61]), Err("truncated pixels"));
    }
}
