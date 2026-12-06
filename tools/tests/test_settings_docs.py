"""The player documents name the Mod Settings categories and rows as the page shows them.

The category names come from src/settings_sections.h. The row labels come from settingLabel in
src/settings_presentation.cpp. A document that names a category or a row must use those texts.
"""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def read(relative):
    return (ROOT / relative).read_text(encoding='utf-8')


def page_categories():
    """The categories of a build without the headset, in the order of the page."""
    found = []
    for name in re.findall(r'\{L"([^"]+)", L"[^"]+", \{', read('src/settings_sections.h')):
        if name != 'VR' and name not in found:
            found.append(name)
    return found


def row_labels():
    text = read('src/settings_presentation.cpp')
    body = text[text.index('const wchar_t* settingLabel'):text.index('const wchar_t* settingTip')]
    return dict(re.findall(r'case setting::(\w+): return L"([^"]*)";', body))


def listed(text, pattern):
    match = re.search(pattern, text, re.S)
    if not match:
        return None
    return [part.strip() for part in re.sub(r'\s+', ' ', match.group(1)).split(',')]


class SettingsDocsTests(unittest.TestCase):
    def test_the_source_gives_categories_and_labels(self):
        self.assertEqual(page_categories(), ['1st view', '3rd view', 'Graphics', 'Combat', 'Controls'])
        self.assertEqual(row_labels()['fingerPoses'], 'Grip animation')

    def test_player_readme_lists_the_categories_of_the_page(self):
        self.assertEqual(listed(read('docs/PLAYER_README.txt'), r'Pick a category \(([^)]*)\)'), page_categories())

    def test_release_checklist_lists_the_categories_of_the_page(self):
        self.assertEqual(
            listed(read('docs/RELEASE_CHECKLIST.md'), r'Every category opens: ([^.]*)\.'), page_categories())

    def test_manual_names_categories_that_the_page_has(self):
        manual = read('src/mod/manual.inl')
        named = re.search(r'rows under (.+?) and (.+?) in \[tcol', manual)
        self.assertIsNotNone(named)
        for name in named.groups():
            self.assertIn(name, page_categories())

    def test_documents_name_the_grip_row_by_its_label(self):
        label = row_labels()['fingerPoses']
        for path in ('src/mod/manual.inl', 'docs/PLAYER_README.txt', 'docs/RELEASE_CHECKLIST.md'):
            self.assertNotIn('Finger grip', read(path), path)
        self.assertIn(label, read('src/mod/manual.inl'))
        self.assertIn(label, read('docs/RELEASE_CHECKLIST.md'))

    def test_manual_does_not_explain_a_hidden_row(self):
        # Parry direction is hidden while parryAimEnabled is false (rowHidden in settings_model.h).
        if 'inline constexpr bool parryAimEnabled = false;' in read('src/settings_model.h'):
            self.assertNotIn(row_labels()['parryDirection'], read('src/mod/manual.inl'))


if __name__ == '__main__':
    unittest.main()
