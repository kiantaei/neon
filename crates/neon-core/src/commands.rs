//! Command registry and fuzzy search for the IDE command palette.

/// A command the IDE can execute.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Command {
    /// Stable identifier dispatched by the IDE.
    pub id: &'static str,
    /// Human readable title shown in the palette.
    pub title: &'static str,
    /// Grouping label, e.g. `Project`, `Scene`, `View`.
    pub group: &'static str,
    /// Key binding hint.
    pub shortcut: &'static str,
    /// One-line explanation.
    pub description: &'static str,
}

/// Every command the IDE understands. Keep this list in sync with
/// `neon-editor`'s dispatcher.
pub const COMMANDS: &[Command] = &[
    Command {
        id: "file.open",
        title: "Open File…",
        group: "File",
        shortcut: "Ctrl+O",
        description: "Open a source file or scene from the project",
    },
    Command {
        id: "file.save",
        title: "Save File",
        group: "File",
        shortcut: "Ctrl+S",
        description: "Write the active editor buffer to disk",
    },
    Command {
        id: "file.save_all",
        title: "Save All Files",
        group: "File",
        shortcut: "Ctrl+Shift+S",
        description: "Write every modified buffer to disk",
    },
    Command {
        id: "file.reload",
        title: "Reload File From Disk",
        group: "File",
        shortcut: "",
        description: "Discard local edits and re-read the file",
    },
    Command {
        id: "project.build",
        title: "Build Engine And Tools",
        group: "Build",
        shortcut: "Ctrl+B",
        description: "Configure and build the C++ engine with CMake",
    },
    Command {
        id: "project.build_tools",
        title: "Build Rust Tooling",
        group: "Build",
        shortcut: "Ctrl+Shift+B",
        description: "cargo build the IDE and MCP server",
    },
    Command {
        id: "project.test",
        title: "Run Engine Test Suite",
        group: "Build",
        shortcut: "Ctrl+T",
        description: "Run the Catch2 suite through the neon CLI",
    },
    Command {
        id: "project.doctor",
        title: "Run Toolchain Doctor",
        group: "Build",
        shortcut: "",
        description: "Inspect compiler, CMake and host capabilities",
    },
    Command {
        id: "project.stop",
        title: "Stop Running Job",
        group: "Build",
        shortcut: "Ctrl+.",
        description: "Terminate the build, test or render job",
    },
    Command {
        id: "scene.new",
        title: "New Scene",
        group: "Scene",
        shortcut: "Ctrl+N",
        description: "Create an empty neon.scene document",
    },
    Command {
        id: "scene.open",
        title: "Open Scene",
        group: "Scene",
        shortcut: "Ctrl+Shift+O",
        description: "Open the selected scene in the viewport and inspector",
    },
    Command {
        id: "scene.validate",
        title: "Validate Scene",
        group: "Scene",
        shortcut: "Ctrl+Shift+V",
        description: "Validate the open scene with the engine",
    },
    Command {
        id: "scene.add_entity",
        title: "Add Entity",
        group: "Scene",
        shortcut: "Ctrl+Enter",
        description: "Add an entity at the camera focus point",
    },
    Command {
        id: "scene.delete_entity",
        title: "Delete Selected Entity",
        group: "Scene",
        shortcut: "Delete",
        description: "Remove the selected entity from the scene",
    },
    Command {
        id: "scene.frame_all",
        title: "Frame All Entities",
        group: "Scene",
        shortcut: "F",
        description: "Frame the whole level in the viewport",
    },
    Command {
        id: "scene.render",
        title: "Render Scene To PNG",
        group: "Scene",
        shortcut: "Ctrl+Shift+R",
        description: "Ray-trace the open scene with the engine renderer",
    },
    Command {
        id: "game.play",
        title: "Play / Pause Scene",
        group: "Game",
        shortcut: "F5",
        description: "Fly the viewport camera to preview the level",
    },
    Command {
        id: "view.editor",
        title: "Show Code Editor",
        group: "View",
        shortcut: "Ctrl+1",
        description: "Switch the center pane to the code editor",
    },
    Command {
        id: "view.viewport",
        title: "Show 3D Viewport",
        group: "View",
        shortcut: "Ctrl+2",
        description: "Switch the center pane to the 3D scene viewport",
    },
    Command {
        id: "view.mcp",
        title: "Show MCP Panel",
        group: "View",
        shortcut: "Ctrl+3",
        description: "Inspect the agent tool surface and recent calls",
    },
    Command {
        id: "view.console",
        title: "Toggle Console",
        group: "View",
        shortcut: "Ctrl+J",
        description: "Show or hide the build output console",
    },
    Command {
        id: "view.sidebar",
        title: "Toggle Project Sidebar",
        group: "View",
        shortcut: "Ctrl+K",
        description: "Show or hide the project explorer",
    },
    Command {
        id: "view.palette",
        title: "Command Palette",
        group: "View",
        shortcut: "Ctrl+P",
        description: "Search and run any IDE command",
    },
    Command {
        id: "view.theme",
        title: "Toggle Light / Dark Theme",
        group: "View",
        shortcut: "Ctrl+Shift+T",
        description: "Switch between the neon dark and daylight palettes",
    },
    Command {
        id: "mcp.start",
        title: "Start Embedded MCP Server",
        group: "Agents",
        shortcut: "",
        description: "Start the NEON MCP server so agents can edit this project",
    },
    Command {
        id: "mcp.stop",
        title: "Stop Embedded MCP Server",
        group: "Agents",
        shortcut: "",
        description: "Stop the embedded MCP server",
    },
    Command {
        id: "mcp.config",
        title: "Write Agent MCP Configuration",
        group: "Agents",
        shortcut: "",
        description: "Write neon-mcp.json describing how to connect this project",
    },
    Command {
        id: "help.docs",
        title: "Open Documentation Index",
        group: "Help",
        shortcut: "F1",
        description: "Open docs/README.md in the editor",
    },
];

/// Fuzzy subsequence match with a preference for contiguous runs.
///
/// Returns a score where higher is better, or `None` when `query` is not a
/// subsequence of `candidate`.
pub fn fuzzy_score(query: &str, candidate: &str) -> Option<i32> {
    if query.is_empty() {
        return Some(0);
    }
    let query: Vec<char> = query.chars().flat_map(char::to_lowercase).collect();
    let candidate: Vec<char> = candidate.chars().flat_map(char::to_lowercase).collect();
    let mut score = 0;
    let mut query_index = 0;
    let mut last_match: Option<usize> = None;
    for (index, ch) in candidate.iter().enumerate() {
        if query_index >= query.len() {
            break;
        }
        if *ch == query[query_index] {
            score += 10;
            if last_match.map(|last| last + 1 == index).unwrap_or(false) {
                score += 8;
            }
            if index == 0 {
                score += 12;
            }
            last_match = Some(index);
            query_index += 1;
        }
    }
    if query_index == query.len() {
        // Prefer shorter candidates and earlier first matches.
        Some(score - (candidate.len() as i32 / 4))
    } else {
        None
    }
}

/// Filters and ranks commands by `query`.
pub fn search<'a>(commands: &'a [Command], query: &str) -> Vec<&'a Command> {
    let mut scored: Vec<(i32, &Command)> = commands
        .iter()
        .filter_map(|command| {
            let haystack = format!("{} {}", command.title, command.group);
            fuzzy_score(query, &haystack).map(|score| (score, command))
        })
        .collect();
    scored.sort_by(|left, right| {
        right
            .0
            .cmp(&left.0)
            .then_with(|| left.1.title.cmp(right.1.title))
    });
    scored.into_iter().map(|(_, command)| command).collect()
}

/// Looks a command up by id.
pub fn find(id: &str) -> Option<&'static Command> {
    COMMANDS.iter().find(|command| command.id == id)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn finds_commands_by_id() {
        assert!(find("project.build").is_some());
        assert!(find("nope").is_none());
    }

    #[test]
    fn ids_are_unique() {
        let mut ids: Vec<&str> = COMMANDS.iter().map(|command| command.id).collect();
        ids.sort();
        let count = ids.len();
        ids.dedup();
        assert_eq!(ids.len(), count, "duplicate command id");
    }

    #[test]
    fn fuzzy_matches_subsequences() {
        assert!(fuzzy_score("bld", "Build Engine And Tools").is_some());
        assert!(fuzzy_score("xyz", "Build Engine And Tools").is_none());
        assert!(fuzzy_score("", "anything").is_some());
    }

    #[test]
    fn ranks_prefix_matches_first() {
        let results = search(COMMANDS, "save");
        assert!(!results.is_empty());
        assert!(results[0].title.to_lowercase().contains("save"));
    }

    #[test]
    fn filters_by_group() {
        let results = search(COMMANDS, "scene");
        assert!(results.iter().any(|command| command.group == "Scene"));
    }
}
