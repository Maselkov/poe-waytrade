//! PoE2's Runeshape Combinations panel: the rewards of the runeshapes found
//! so far, read off the screen to be priced. The panel can't be copied, so
//! each price check sends the strip of the frame where the panel's title
//! would be (RUNETITLE), matched against the title's picture: a millisecond
//! or two, where OCR would take a few hundred on every core. Only if it's
//! there does the layer send the panel's column of reward text (RUNESHAPE:
//! not the runes left of it, less to read and nothing for OCR to run into
//! the text), whose lines that name an item are its rewards ("3x Greater
//! Orb of Transmutation", "1x Uncut Skill Gem (Level 19)", "Uncut Skill
//! Gem"). The title's end above them, OCR's guesses at a few letters in the
//! art, and "Undiscovered" rows name nothing.

use std::sync::OnceLock;

use crate::ocr::Line;
use crate::scan::{Gray, Vocabulary};

/// The panel's title, grey, as the game draws it in a frame TITLE_AT high.
const TITLE_PNG: &[u8] = include_bytes!("../assets/runeshape-title.png");
const TITLE_AT: f32 = 1440.0;
/// The score (normalized cross-correlation) the title needs: it's the same
/// over any background (0.99 between the two screenshots it's from), and
/// text-like art elsewhere scores far less.
const TITLE_SCORE: f32 = 0.75;

/// Whether the panel's title is in `strip`, a grey part of a frame
/// `frame_height` high at its full resolution.
pub fn title_visible(strip: &Gray, frame_height: u32) -> bool {
    static TITLE: OnceLock<Gray> = OnceLock::new();
    let title = TITLE.get_or_init(|| crate::scan::decode_gray_png(TITLE_PNG));
    crate::scan::find_one(strip, title, frame_height as f32 / TITLE_AT, TITLE_SCORE).is_some()
}

/// One reward row: how many of what.
#[derive(Debug, Clone, PartialEq)]
pub struct Reward {
    pub count: u32,
    /// As the game names it, with an uncut gem's level ("Uncut Skill Gem
    /// (Level 19)", poe.ninja's name for it).
    pub name: String,
    /// The trade site's group for it: "currency", "gem"...
    pub group: String,
    /// Where its text ends, and its middle and height, in the read image's
    /// pixels: its price tag goes beside it.
    pub right: f32,
    pub middle: f32,
    pub height: f32,
}

/// The rewards in the lines read off the panel's reward column, top to
/// bottom.
pub fn read(lines: &[Line], vocabulary: &Vocabulary) -> Vec<Reward> {
    // Rewards are right-aligned. The first one says where they end: a name
    // read elsewhere, or past it, is OCR seeing words in the art.
    let mut sorted: Vec<&Line> = lines.iter().collect();
    sorted.sort_by(|a, b| a.y.total_cmp(&b.y));
    let mut rewards = Vec::new();
    let mut edge: Option<f32> = None;
    for line in sorted {
        let right = line.x + line.w;
        if edge.is_some_and(|e| (right - e).abs() > line.h) {
            continue;
        }
        if let Some(mut reward) = reward(&line.text, vocabulary) {
            edge.get_or_insert(right);
            (reward.right, reward.middle, reward.height) = (right, line.y + line.h / 2.0, line.h);
            rewards.push(reward);
        }
    }
    rewards
}

/// The reward a row's line names: the most of its last words that name an
/// item (OCR can run a row's runes into its text: "Co26101 3x Greater Orb
/// of Transmutation").
fn reward(text: &str, vocabulary: &Vocabulary) -> Option<Reward> {
    let words: Vec<&str> = text.split_whitespace().collect();
    (0..words.len()).find_map(|from| {
        let text = words[from..].join(" ");
        let (count, rest) = split_count(&text);
        let (rest, level) = split_level(rest);
        let found = vocabulary.base(rest)?;
        let name = match level {
            Some(level) => format!("{} (Level {level})", found.base),
            None => found.base.clone(),
        };
        Some(Reward { count, name, group: found.group.clone(), right: 0.0, middle: 0.0, height: 0.0 })
    })
}

/// "3x Greater Orb" -> (3, "Greater Orb"); no count is one. The game's
/// script reads as "IX", "1X" or "3?" now and then.
fn split_count(text: &str) -> (u32, &str) {
    let text = text.trim();
    if let Some((first, rest)) = text.split_once(' ')
        && let Some(n) = first.strip_suffix(['x', 'X', '×', '?'])
        && let Some(count) = digits(n)
    {
        return (count, rest.trim());
    }
    (1, text)
}

/// A count as OCR reads the game's digits: a one can come out as I, l or |.
fn digits(s: &str) -> Option<u32> {
    if s.is_empty() || s.len() > 3 {
        return None;
    }
    s.chars().try_fold(0u32, |n, c| {
        let d = match c {
            '0'..='9' => c.to_digit(10)?,
            'I' | 'l' | 'i' | '|' => 1,
            'O' | 'o' => 0,
            _ => return None,
        };
        Some(n * 10 + d)
    })
}

/// "Uncut Skill Gem (Level 19)" -> ("Uncut Skill Gem", Some(19)).
fn split_level(text: &str) -> (&str, Option<u32>) {
    let Some(at) = text.to_ascii_uppercase().find("(LEVEL") else { return (text, None) };
    let level: String =
        text[at + 6..].chars().skip_while(|c| !c.is_ascii_digit()).take_while(char::is_ascii_digit).collect();
    (text[..at].trim(), level.parse().ok())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::trade::NamedItem;
    use std::sync::Arc;

    fn vocabulary() -> Vocabulary {
        let currency = |base: &str| NamedItem { name: None, base: base.into(), group: "currency".into() };
        Vocabulary::new(Arc::new(vec![
            currency("Greater Orb of Transmutation"),
            currency("Orb of Transmutation"),
            currency("Orb of Alchemy"),
            currency("Artificer's Orb"),
            currency("Uncut Skill Gem"),
            currency("Ward Rune"),
            currency("Mind Rune"),
            currency("Body Rune"),
            // Not a reward: OCR reads "PEN" in the panel's art.
            currency("Pin"),
        ]))
    }

    #[test]
    fn counts_as_ocr_reads_them() {
        assert_eq!(split_count("3X Greater Orb"), (3, "Greater Orb"));
        assert_eq!(split_count("Ix Ward Rune"), (1, "Ward Rune"));
        assert_eq!(split_count("3? Artificer's Orh"), (3, "Artificer's Orh"));
        assert_eq!(split_count("10x Orb"), (10, "Orb"));
        assert_eq!(split_count("Uncut Skill Gem"), (1, "Uncut Skill Gem"));
        assert_eq!(split_count("Mix Rune"), (1, "Mix Rune"));
        assert_eq!(split_level("Uncut Skill Gem (Level 19)"), ("Uncut Skill Gem", Some(19)));
        assert_eq!(split_level("Uncut Skill Gem"), ("Uncut Skill Gem", None));
    }

    /// The rewards read off a fixture (the panel's place in a 1440 pixel
    /// high frame, from its left edge) as the layer sends them: its reward
    /// column, x 0.23-0.55 of the frame's height.
    fn rewards(fixture: &str) -> Vec<(u32, String)> {
        let (rgb, w, h) = crate::ocr::tests::load_png(fixture);
        let (x0, x1) = ((0.23f32 * 1440.0) as usize, (0.55f32 * 1440.0) as usize);
        let column: Vec<u8> = (0..h).flat_map(|y| rgb[(y * w + x0) * 3..(y * w + x1) * 3].to_vec()).collect();
        let lines = crate::ocr::read(&column, x1 - x0, h).unwrap();
        read(&lines, &vocabulary()).into_iter().map(|r| (r.count, r.name)).collect()
    }

    #[test]
    fn reads_the_panel() {
        if !crate::ocr::tests::models_available() {
            return;
        }
        let want = |rows: &[(u32, &str)]| rows.iter().map(|&(n, s)| (n, s.to_string())).collect::<Vec<_>>();
        assert_eq!(
            rewards("runeshape-five.png"),
            want(&[
                (3, "Greater Orb of Transmutation"),
                (1, "Uncut Skill Gem (Level 19)"),
                (1, "Ward Rune"),
                (1, "Mind Rune"),
                (1, "Uncut Skill Gem"),
            ])
        );
        // An undiscovered row names nothing.
        assert_eq!(rewards("runeshape-undiscovered.png"), want(&[(1, "Orb of Alchemy"), (3, "Artificer's Orb")]));
    }

    /// A fixture's top rows (the layer's title strip: the fixtures start
    /// where it does), grey, scaled to a frame `height` high.
    fn strip(fixture: &str, rows: usize, height: u32) -> Gray {
        let (rgb, w, _) = crate::ocr::tests::load_png(fixture);
        let pixels =
            rgb[..w * rows * 3].chunks(3).map(|p| ((p[0] as u32 * 3 + p[1] as u32 * 6 + p[2] as u32) / 10) as u8);
        let g = Gray { width: w, height: rows, pixels: pixels.collect() };
        let k = height as f32 / 1440.0;
        g.resized((w as f32 * k) as usize, (rows as f32 * k) as usize)
    }

    #[test]
    fn says_where_rows_are() {
        if !crate::ocr::tests::models_available() {
            return;
        }
        let (rgb, w, h) = crate::ocr::tests::load_png("runeshape-five.png");
        let (x0, x1) = ((0.23f32 * 1440.0) as usize, (0.55f32 * 1440.0) as usize);
        let column: Vec<u8> = (0..h).flat_map(|y| rgb[(y * w + x0) * 3..(y * w + x1) * 3].to_vec()).collect();
        let rows = read(&crate::ocr::read(&column, x1 - x0, h).unwrap(), &vocabulary());
        // The rows' text ends together, 713 pixels from the frame's edge; the
        // rows are 63 apart, the first's middle 114 under the fixture's top.
        for (i, r) in rows.iter().enumerate() {
            assert!((r.right + x0 as f32 - 713.0).abs() < 4.0, "{r:?}");
            assert!((r.middle - (114.0 + 63.0 * i as f32)).abs() < 6.0, "{r:?}");
        }
    }

    #[test]
    fn finds_the_title() {
        let started = std::time::Instant::now();
        assert!(title_visible(&strip("runeshape-five.png", 115, 1440), 1440));
        assert!(title_visible(&strip("runeshape-undiscovered.png", 115, 1440), 1440));
        eprintln!("two title checks in {}ms", started.elapsed().as_millis());
        // At 1080p, the UI three quarters the size.
        assert!(title_visible(&strip("runeshape-five.png", 115, 1080), 1080));
        // Other parts of the game: not the title.
        for (fixture, rows) in [("vault-half.png", 200), ("heist-half.png", 200), ("mothers-embrace.png", 115)] {
            assert!(!title_visible(&strip(fixture, rows, 1440), 1440), "{fixture}");
        }
        // The panel's rows under the title: not it either.
        let (rgb, w, h) = crate::ocr::tests::load_png("runeshape-five.png");
        let rows = &rgb[w * 115 * 3..w * h.min(400) * 3];
        let pixels = rows.chunks(3).map(|p| ((p[0] as u32 * 3 + p[1] as u32 * 6 + p[2] as u32) / 10) as u8);
        assert!(!title_visible(&Gray { width: w, height: rows.len() / 3 / w, pixels: pixels.collect() }, 1440));
    }
}
