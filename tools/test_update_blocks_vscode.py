import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


UPDATER = Path(__file__).with_name("update_blocks_vscode.py")


class UpdateBlocksVSCodeTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.blocks = Path(temporary.name) / "Blocks"
        self.blocks.mkdir()
        self.workspace = self.blocks / "Blocks.code-workspace"
        self.vscode = self.blocks / ".vscode"

    def run_updater(self):
        subprocess.run([sys.executable, str(UPDATER), "--blocks-dir", str(self.blocks)], check=True)

    def test_embedded_launch_preserves_tasks_and_replaces_game_binary(self):
        workspace = {
            "folders": [{"name": "projectairsim", "path": "../.."}, {"path": "."}],
            "tasks": {"version": "2.0.0", "tasks": [{"label": "Build", "type": "shell"}]},
            "launch": {"version": "0.2.0", "configurations": [{
                "name": "Blocks", "program": r"C:\UnrealGame-projects\UnrealGame-Win64-DebugGame.exe",
                "preLaunchTask": "Build", "console": "externalTerminal",
            }]},
        }
        self.workspace.write_text(json.dumps(workspace), encoding="utf-8-sig")
        self.run_updater()
        result = json.loads(self.workspace.read_text(encoding="utf-8"))
        self.assertEqual(result["tasks"], workspace["tasks"])
        self.assertEqual(result["folders"], workspace["folders"])
        config, current, hello = result["launch"]["configurations"]
        self.assertEqual(config["program"], r"C:\UnrealGame-projects\Blocks-Win64-DebugGame.exe")
        self.assertEqual(config["console"], "internalConsole")
        self.assertEqual(config["preLaunchTask"], "Build")
        self.assertEqual(current["program"], "${file}")
        self.assertTrue(hello["program"].startswith("${workspaceFolder:projectairsim}/"))
        self.assertFalse((self.vscode / "launch.json").exists())
        self.run_updater()
        self.assertEqual(json.loads(self.workspace.read_text(encoding="utf-8")), result)

    def test_legacy_launch_and_settings_remain_in_vscode(self):
        legacy_workspace = '{"folders": [{"path": "."}]}'
        self.workspace.write_text(legacy_workspace, encoding="utf-8")
        self.vscode.mkdir()
        launch = self.vscode / "launch.json"
        launch.write_text('{"configurations": [{"name": "existing"}]}', encoding="utf-8-sig")
        settings = self.vscode / "settings.json"
        settings.write_text('{"python.analysis.extraPaths": ["existing"]}', encoding="utf-8")
        self.run_updater()
        self.assertEqual(self.workspace.read_text(encoding="utf-8"), legacy_workspace)
        self.assertEqual(len(json.loads(launch.read_text(encoding="utf-8"))["configurations"]), 3)
        self.assertEqual(json.loads(settings.read_text(encoding="utf-8"))["python.analysis.extraPaths"],
                         ["existing", "../../client/python/projectairsim/src"])

    def test_embedded_windows_generated_source_map(self):
        self.workspace.write_text(
            r'{"launch":{"configurations":[{"name":"Debug","sourceFileMap":{"D:\build\++UE5\Sync":"source"}}]}}',
            encoding="utf-8",
        )
        self.run_updater()
        config = json.loads(self.workspace.read_text(encoding="utf-8"))["launch"]["configurations"][0]
        self.assertEqual(config["sourceFileMap"], {r"D:\build\++UE5\Sync": "source"})

    def test_creates_launch_at_legacy_location_without_workspace(self):
        self.run_updater()
        launch = json.loads((self.vscode / "launch.json").read_text(encoding="utf-8"))
        self.assertEqual(launch["version"], "0.2.0")
        self.assertEqual(len(launch["configurations"]), 2)


if __name__ == "__main__":
    unittest.main()
