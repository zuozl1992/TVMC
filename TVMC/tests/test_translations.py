"""Check catalogs against Qt's own source extraction, including C++ contexts."""
import argparse
from collections import Counter
from pathlib import Path
import re
import subprocess
import tempfile
import xml.etree.ElementTree as ET


def messages(path):
    result = {}
    for context in ET.parse(path).findall('context'):
        for message in context.findall('message'):
            translation = message.find('translation')
            if translation is not None and translation.get('type') in ('vanished', 'obsolete'):
                continue
            key = (context.findtext('name'), message.findtext('source'))
            assert key not in result, f'{path}: duplicate message {key}'
            result[key] = translation
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--lupdate', required=True)
    args = parser.parse_args()
    project = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix='tvmc-translations-') as temp:
        extracted = Path(temp) / 'extracted.ts'
        subprocess.run([args.lupdate, str(project / 'src'), str(project / 'resources/qml'),
                        '-no-obsolete', '-locations', 'none', '-ts', str(extracted)], check=True)
        required = messages(extracted)
        for language in ('en_US', 'zh_CN'):
            catalog = messages(project / f'resources/translations/TVMC_{language}.ts')
            assert required.keys() == catalog.keys(), (
                f'{language}: missing {required.keys() - catalog.keys()}, '
                f'stale {catalog.keys() - required.keys()}')
            for (context, source), translation in catalog.items():
                assert translation is not None, (language, context, source)
                text = ''.join(translation.itertext())
                assert text.strip() and translation.get('type') != 'unfinished', (language, context, source)
                assert Counter(re.findall(r'%(?:L?\d+|n)', source)) == Counter(
                    re.findall(r'%(?:L?\d+|n)', text)), (language, context, source, 'placeholders')
                if language == 'en_US':
                    assert not re.search(r'[\u4e00-\u9fff]', text), (context, source, 'untranslated Chinese')
            print(f'{language}: {len(catalog)} translations complete; placeholders match.')


if __name__ == '__main__':
    main()
