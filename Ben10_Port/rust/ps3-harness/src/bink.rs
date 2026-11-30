use std::collections::{BTreeMap, HashMap};
use std::error::Error;
use std::fs;
use std::path::Path;

#[derive(Default)]
struct Summary {
    tasks_started: usize,
    tasks_ended: usize,
    polls: usize,
    writes: usize,
    matched: usize,
    pending: usize,
    poll_to_dma_us: Vec<u64>,
    longest_match: Option<(u64, u32, u32, u32)>,
}

fn number(fields: &BTreeMap<&str, &str>, name: &str) -> Result<u64, Box<dyn Error>> {
    let value = fields.get(name).ok_or_else(|| format!("missing {name}"))?;
    if let Some(hex) = value.strip_prefix("0x") {
        Ok(u64::from_str_radix(hex, 16)?)
    } else {
        Ok(value.parse()?)
    }
}

fn inspect(log: &str) -> Result<Summary, Box<dyn Error>> {
    let mut events = Vec::new();
    for line in log.lines().filter_map(|line| line.strip_prefix("[bink-progress] ")) {
        let fields: BTreeMap<_, _> = line.split_whitespace()
            .filter_map(|part| part.split_once('=')).collect();
        events.push((number(&fields, "seq")?, fields));
    }
    events.sort_unstable_by_key(|(seq, _)| *seq);

    let mut summary = Summary::default();
    let mut waiting = HashMap::<u32, (u32, u64)>::new();
    for (_, fields) in events {
        match fields.get("event").copied() {
            Some("task_start") => summary.tasks_started += 1,
            Some("task_end") => summary.tasks_ended += 1,
            Some("ppu_poll") => {
                summary.polls += 1;
                let ea = u32::try_from(number(&fields, "completion_ea")?)?;
                let cursor = u32::try_from(number(&fields, "cursor")?)?;
                let completion = u32::try_from(number(&fields, "completion")?)?;
                if cursor != completion {
                    waiting.remove(&ea);
                    continue;
                }
                let tick = number(&fields, "tick_us")?;
                let pending = waiting.entry(ea).or_insert((cursor, tick));
                if pending.0 != cursor {
                    *pending = (cursor, tick);
                }
            }
            Some("spu_write") if fields.get("field") == Some(&"completion") => {
                summary.writes += 1;
                let ea = u32::try_from(number(&fields, "ea")?)?;
                let value = u32::try_from(number(&fields, "value")?)?;
                let tick = number(&fields, "tick_us")?;
                if let Some(&(cursor, begin)) = waiting.get(&ea) {
                    if value != cursor && tick >= begin {
                        let elapsed = tick - begin;
                        let pc = u32::try_from(number(&fields, "pc")?)?;
                        summary.matched += 1;
                        summary.poll_to_dma_us.push(elapsed);
                        if summary.longest_match.is_none_or(|(longest, ..)| elapsed > longest) {
                            summary.longest_match = Some((elapsed, ea, pc, value));
                        }
                        waiting.remove(&ea);
                    }
                }
            }
            _ => {}
        }
    }
    summary.pending = waiting.len();
    Ok(summary)
}

pub fn run(path: &Path) -> Result<(), Box<dyn Error>> {
    let bytes = fs::read(path)?;
    let mut summary = inspect(&String::from_utf8_lossy(&bytes))?;
    println!("task_starts={} task_ends={} polls={} completion_dma_writes={} matched={} pending={}",
        summary.tasks_started, summary.tasks_ended, summary.polls, summary.writes,
        summary.matched, summary.pending);
    if !summary.poll_to_dma_us.is_empty() {
        summary.poll_to_dma_us.sort_unstable();
        let waits = &summary.poll_to_dma_us;
        let percentile = |percent: usize| waits[(waits.len() * percent).div_ceil(100) - 1];
        println!("observed_poll_to_dma_us p50={} p95={} p99={} over_100ms={}",
            percentile(50), percentile(95), percentile(99),
            waits.iter().filter(|&&wait| wait > 100_000).count());
    }
    if let Some((elapsed, ea, pc, value)) = summary.longest_match {
        println!("longest_observed_poll_to_dma_us={elapsed} ea=0x{ea:08X} spu_pc=0x{pc:05X} value={value}");
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn matches_only_progress_on_the_polled_address_in_sequence_order() {
        let log = concat!(
            "[bink-progress] seq=4 tick_us=500 event=spu_write field=completion ea=0x1000 value=2 pc=0x3050\n",
            "[bink-progress] seq=1 tick_us=100 event=ppu_poll completion_ea=0x1000 cursor=0 completion=0\n",
            "[bink-progress] seq=2 tick_us=200 event=spu_write field=cursor ea=0x1000 value=2 pc=0x2050\n",
            "[bink-progress] seq=3 tick_us=300 event=spu_write field=completion ea=0x1004 value=2 pc=0x2050\n",
        );
        let summary = inspect(log).unwrap();
        assert_eq!(summary.writes, 2);
        assert_eq!(summary.matched, 1);
        assert_eq!(summary.pending, 0);
        assert_eq!(summary.poll_to_dma_us, vec![400]);
        assert_eq!(summary.longest_match, Some((400, 0x1000, 0x3050, 2)));
    }
}
