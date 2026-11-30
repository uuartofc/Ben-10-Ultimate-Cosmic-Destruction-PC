use std::error::Error;
use std::fs;
use std::path::Path;

#[derive(Default)]
struct Stage {
    frame_count: usize,
    occluded_count: usize,
    delta_ms: Vec<f64>,
    render_ms: Vec<f64>,
    fence_ms: Vec<f64>,
    upload_mib: Vec<f64>,
    truncated_draws: u64,
}

fn stage_stats(trace: &str, minimum_draws: u32) -> Result<Stage, Box<dyn Error>> {
    let mut lines = trace.lines();
    let header = lines.next().ok_or("empty trace")?.trim_start_matches('\u{feff}');
    let columns: Vec<_> = header.split(',').collect();
    let required = |name: &str| -> Result<usize, Box<dyn Error>> {
        columns.iter().position(|column| *column == name)
            .ok_or_else(|| format!("missing {name} in present trace").into())
    };
    let flip_column = required("guest_flips")?;
    let draw_column = required("draws")?;
    let movie_column = required("movie")?;
    let called_column = required("present_called")?;
    let result_column = required("hr")?;
    let time_column = required("present_return_ms")?;
    let render_column = required("render_cpu_ms")?;
    let fence_column = required("gpu_sync_ms")?;
    let vertex_column = required("vp_vertex_bytes")?;
    let index_column = columns.iter().position(|column| *column == "vp_index_bytes");
    let truncate_column = required("tri_draws_truncated")?;

    let mut result = Stage::default();
    let mut previous = None::<(u64, f64)>;
    for line in lines {
        let fields: Vec<_> = line.split(',').collect();
        if fields.len() != columns.len() {
            // The background runner can stop the process during its final write.
            previous = None;
            continue;
        }
        if fields[called_column] != "1" {
            continue;
        }
        let occluded = fields[result_column].eq_ignore_ascii_case("0x087A0001");
        if fields[movie_column] != "0" || fields[draw_column].parse::<u32>()? < minimum_draws
            || (!occluded && fields[result_column] != "0x00000000")
        {
            previous = None;
            continue;
        }
        let flip = fields[flip_column].parse::<u64>()?;
        let time = fields[time_column].parse::<f64>()?;
        if let Some((previous_flip, previous_time)) = previous {
            if previous_flip.checked_add(1) == Some(flip) && time >= previous_time {
                result.delta_ms.push(time - previous_time);
            }
        }
        previous = Some((flip, time));
        let index_bytes = index_column.map_or(Ok(0), |column| fields[column].parse::<u64>())?;
        let vertex_bytes = fields[vertex_column].parse::<u64>()?;
        result.frame_count += 1;
        result.occluded_count += usize::from(occluded);
        result.render_ms.push(fields[render_column].parse()?);
        result.fence_ms.push(fields[fence_column].parse()?);
        result.upload_mib.push((vertex_bytes + index_bytes) as f64 / (1024.0 * 1024.0));
        result.truncated_draws += fields[truncate_column].parse::<u64>()?;
    }
    Ok(result)
}

fn report(name: &str, values: &mut [f64]) {
    if values.is_empty() {
        println!("  {name} no samples");
        return;
    }
    values.sort_unstable_by(f64::total_cmp);
    let percentile = |pct: f64| values[((values.len() as f64 * pct).ceil() as usize).saturating_sub(1)];
    println!(
        "  {name} n={} p50={:.3} p95={:.3} p99={:.3} max={:.3}",
        values.len(), percentile(0.50), percentile(0.95), percentile(0.99),
        values[values.len() - 1],
    );
}

pub fn run(path: &Path, minimum_draws: u32) -> Result<(), Box<dyn Error>> {
    let mut result = stage_stats(&fs::read_to_string(path)?, minimum_draws)?;
    println!("{} min_draws={minimum_draws} presents={} occluded={} truncated_draws={}",
             path.display(), result.frame_count, result.occluded_count, result.truncated_draws);
    report("present_interval_ms", &mut result.delta_ms);
    report("render_cpu_ms", &mut result.render_ms);
    report("gpu_sync_ms", &mut result.fence_ms);
    report("vertex_and_index_mib", &mut result.upload_mib);
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn compares_consecutive_gameplay_flips_and_includes_index_bytes() {
        let trace = concat!(
            "guest_flips,draws,movie,present_called,hr,present_return_ms,render_cpu_ms,gpu_sync_ms,vp_vertex_bytes,tri_draws_truncated,vp_index_bytes\n",
            "8,900,0,1,0x087A0001,10,3,0.1,1048576,0,1048576\n",
            "9,900,0,1,0x00000000,42,4,0.1,1048576,0,0\n",
            "10,900,1,1,0x00000000,80,4,0.1,1048576,0,0\n",
            "11,900,0,1,0x00000000,90,4,0.1,1048576,1,0\n",
            "12,900,0,1",
        );
        let result = stage_stats(trace, 850).unwrap();
        assert_eq!(result.frame_count, 3);
        assert_eq!(result.occluded_count, 1);
        assert_eq!(result.delta_ms, vec![32.0]);
        assert_eq!(result.upload_mib, vec![2.0, 1.0, 1.0]);
        assert_eq!(result.truncated_draws, 1);
    }
}
