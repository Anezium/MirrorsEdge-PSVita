"""Inject one fault in memory at a time. Require a failed assertion, then a clean pass."""
import inspect
import io
import unittest
from unittest.mock import patch

from test_user_setup import Setup, app, detect, transfer
from tools.user_setup import manifest
import install

MUTANTS = [
    ('version', detect, 'validate', 'summary = me_unpack.Summary(f)',
     'try:\n                    summary = me_unpack.Summary(f)\n'
     '                except ValueError as exc:\n'
     '                    if "unsupported version" in str(exc): continue\n'
     '                    raise'),
    ('profile', manifest, 'protected', 'return part.casefold() in PROTECTED',
     'if part.casefold() == "profile.sav": return False\n    return part.casefold() in PROTECTED'),
    ('readback', transfer, 'local', 'if card.sha256(target) != files[name]:', 'if False:'),
    ('vdf', detect, 'libraries', "row.get('path')", "row.get('missing')"),
    ('difference', transfer, 'local', 'if not target.is_file() or card.sha256(target) != files[name]:', 'if True:'),
    ('vpk', transfer, 'validate_vpk', "check_title(archive.read('sce_sys/param.sfo'))", "pass"),
    ('shrink_manifest', install, 'loader_order', 'if not zone:', 'if True:'),
    ('once_conflict', manifest, 'retained', 'shipped(files,', 'shipped(dict.fromkeys(files),'),
    ('shrink_manifest', transfer, 'shrink', 'write_manifest(stage, kept)', 'write_manifest(stage, files)'),
    ('shrink_confirmation', app, 'request_shrink', 'if messagebox.askyesno', 'if not messagebox.askyesno'),
    ('shrink_interrupted', transfer, 'shrink', 'if dry_run:', 'if False:'),
    ('shrink_recovery_preserves_unknown', transfer, 'recover', 'digest(backup) != files[name]', 'False'),
    ('upgrade_usb', transfer, 'prune_previous', 'delete(name)', 'pass'),
    ('upgrade_changed', transfer, 'prune_previous', 'actual != expected or ', ''),
    ('upgrade_ftp', transfer, 'prune_previous', 'keeper not in verified', 'False'),
]


def run(test):
    output = io.StringIO()
    result = unittest.TextTestRunner(stream=output).run(Setup('test_' + test))
    if result.errors or result.skipped or result.testsRun != 1:
        raise RuntimeError(output.getvalue())
    return result.wasSuccessful()


def main():
    for test, module, name, old, new in MUTANTS:
        original = getattr(module, name)
        source = inspect.getsource(original)
        if source.count(old) != 1:
            raise RuntimeError(f'{test} — stale mutation')
        namespace = vars(module).copy()
        exec(compile(source.replace(old, new), f'<mutant {test}>', 'exec'), namespace)
        with patch.object(module, name, namespace[name]):
            if run(test):
                raise RuntimeError(f'{test} — survived')
        print('RED', test, name)
    for test, _, name, *_ in MUTANTS:
        if not run(test):
            raise RuntimeError(f'{test} — baseline failed')
        print('GREEN', test, name)
    print(f'{len(MUTANTS)}/{len(MUTANTS)} RED then GREEN')


if __name__ == '__main__':
    main()
