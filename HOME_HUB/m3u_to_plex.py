#!/usr/bin/env python3
"""Export static HDHomeRun JSON files for Plex from an extended M3U playlist."""

import argparse
from collections import defaultdict
import json
from pathlib import Path
import re
from urllib.parse import quote, unquote_plus, urlsplit, urlunsplit
import xml.etree.ElementTree as ET


EXTINF = re.compile(r'#EXTINF:((?:"[^"]*"|[^",])*),(.*)')
ATTRIBUTES = re.compile(r'(?:^|\s)([\w-]+)\s*=\s*(?:"([^"]*)"|([^\s"]+))')
CHANNEL_NUMBER = re.compile(r'[1-9][0-9]*(?:\.[0-9]+)?')
DEFAULT_BASE_URL = 'http://127.0.0.1:8080'


def parse_http_base(value):
    url = urlsplit(value)
    if (url.scheme not in ('http', 'https') or not url.hostname
            or url.username is not None or '?' in value or '#' in value
            or any(char.isspace() for char in value)):
        raise ValueError('expected an HTTP(S) base URL without credentials, query or fragment')
    if url.port == 0:
        raise ValueError('expected a nonzero port')
    return value.rstrip('/')


def default_base_url():
    try:
        import tomllib
    except ImportError:
        return DEFAULT_BASE_URL

    config_path = Path(__file__).resolve().parent / 'data' / 'config.toml'
    if not config_path.is_file():
        return DEFAULT_BASE_URL
    with config_path.open('rb') as config:
        return tomllib.load(config).get('plex', {}).get('base_url', DEFAULT_BASE_URL)


def read_playlist(path, proxy_url):
    entries = []
    pending = None
    with path.open(encoding='utf-8-sig') as playlist:
        for line_number, raw_line in enumerate(playlist, 1):
            line = raw_line.strip()
            if line.startswith('#EXTINF:'):
                if pending is not None:
                    raise ValueError(f'line {pending[0]}: missing stream URL')
                match = EXTINF.fullmatch(line)
                if match is None:
                    raise ValueError(f'line {line_number}: expected #EXTINF metadata and a channel name')
                metadata, name = match.groups()
                attrs = {key.lower(): quoted or bare
                         for key, quoted, bare in ATTRIBUTES.findall(metadata)}
                name = name.strip() or attrs.get('tvg-name', '').strip()
                number = next((attrs[key].strip() for key in ('tvg-chno', 'tvg-id')
                               if key in attrs and CHANNEL_NUMBER.fullmatch(attrs[key].strip())), None)
                pending = (line_number, name, number, attrs.get('tvg-id', '').strip(),
                           attrs.get('tvg-logo', '').strip())
            elif line and not line.startswith('#'):
                if pending is None:
                    raise ValueError(f'line {line_number}: stream URL has no #EXTINF entry')
                _, name, number, guide_id, logo = pending
                url = urlsplit(line)
                if not url.hostname or any(char.isspace() for char in line):
                    raise ValueError(f'line {line_number}: expected an absolute stream URL')
                if url.scheme in ('udp', 'rtp'):
                    if not proxy_url:
                        raise ValueError(f'line {line_number}: {url.scheme} stream requires --proxy-url')
                    if not url.port:
                        raise ValueError(f'line {line_number}: {url.scheme} stream requires a port')
                    endpoint = line.split('://', 1)[1].removeprefix('@')
                    line = f'{proxy_url}/{url.scheme}/{endpoint}'
                elif url.scheme not in ('http', 'https'):
                    raise ValueError(f'line {line_number}: unsupported stream protocol {url.scheme}')
                entries.append((name, number, line, guide_id, logo))
                pending = None
    if pending is not None:
        raise ValueError(f'line {pending[0]}: missing stream URL')
    if not entries:
        raise ValueError('no channels found in the M3U playlist')
    return entries


def plex_stream_url(url):
    parts = urlsplit(url)
    # Plex appends ?transcode=heavy. The IPTV proxy rejects that suffix in an FCC endpoint.
    parameters = parts.query.split('&')
    retained = [item for item in parameters if unquote_plus(item.partition('=')[0]).lower() != 'fcc']
    if retained == parameters:
        return url
    return urlunsplit(parts._replace(query='&'.join(retained)))


def build_lineup(entries):
    reserved = {number for _, number, _, _, _ in entries if number is not None}
    used = set()
    next_number = 1
    lineup = []
    for name, number, url, _, _ in entries:
        if number is None or number in used:
            while str(next_number) in reserved or str(next_number) in used:
                next_number += 1
            number = str(next_number)
            next_number += 1
        used.add(number)
        lineup.append({'GuideNumber': number, 'GuideName': name or f'Channel {number}',
                       'URL': plex_stream_url(url)})
    return lineup


def copy_programme(guide, programme, number):
    exported = ET.SubElement(guide, 'programme', programme.attrib)
    exported.set('channel', number)
    exported.extend(programme)


def xmltv_icon_url(url):
    parts = urlsplit(url)
    if parts.scheme not in ('http', 'https') or url.isascii() and ' ' not in url:
        return url
    return urlunsplit(parts._replace(
        path=quote(parts.path, safe="/%:@!$&'()*+,;="),
        query=quote(parts.query, safe="%/?@!$&'()*+,;=:"),
        fragment=quote(parts.fragment, safe="%/?@!$&'()*+,;=:"),
    ))


def build_xmltv(entries, lineup, source_path, *, fallback_id=None, include_logos=True):
    guide = ET.Element('tv', {'generator-info-name': 'HOME_HUB'})
    channel_numbers = defaultdict(list)
    for (_, _, _, guide_id, logo), row in zip(entries, lineup):
        number = row['GuideNumber']
        channel = ET.SubElement(guide, 'channel', id=number)
        ET.SubElement(channel, 'display-name').text = row['GuideName']
        if include_logos and logo:
            ET.SubElement(channel, 'icon', src=xmltv_icon_url(logo))
        if guide_id:
            channel_numbers[guide_id].append(number)

    matched = set()
    if source_path is not None:
        source = ET.parse(source_path).getroot()
        if source.tag != 'tv':
            raise ValueError('--xmltv must point to an XMLTV file with a <tv> root')
        fallback = []
        for programme in source.iterfind('programme'):
            guide_id = programme.get('channel')
            if guide_id == fallback_id and fallback_id is not None:
                fallback.append(programme)
            for number in channel_numbers.get(guide_id, ()):
                matched.add(number)
                copy_programme(guide, programme, number)
        if fallback_id is not None:
            unmatched = [row['GuideNumber'] for row in lineup if row['GuideNumber'] not in matched]
            if unmatched and not fallback:
                raise ValueError(f'upstream XMLTV has no programmes for fallback channel {fallback_id}')
            for number in unmatched:
                for programme in fallback:
                    copy_programme(guide, programme, number)
    ET.indent(guide)
    return ET.ElementTree(guide), matched


def write_export(output_dir, lineup, guide, *, base_url, name, device_id):
    files = {
        'discover.json': {
            'FriendlyName': name,
            'Manufacturer': 'TVMC',
            'ModelNumber': 'HDTC-2US',
            'FirmwareName': 'hdhomeruntc_atsc',
            'FirmwareVersion': '20261229',
            'DeviceID': device_id.upper(),
            'DeviceAuth': 'homehub-plex-test',
            'TunerCount': 1,
            'BaseURL': base_url,
            'LineupURL': f'{base_url}/lineup.json',
        },
        'lineup_status.json': {
            'ScanInProgress': 0,
            'ScanPossible': 0,
            'Source': 'Cable',
            'SourceList': ['Cable'],
        },
        'lineup.json': lineup,
    }
    output_dir.mkdir(parents=True, exist_ok=True)
    for filename, data in files.items():
        path = output_dir / filename
        path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    if guide is not None:
        guide.write(output_dir / 'xmltv.xml', encoding='utf-8', xml_declaration=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('playlist', type=Path, help='input UTF-8 M3U playlist')
    parser.add_argument('--output-dir', type=Path, required=True, help='directory for the three JSON files')
    parser.add_argument('--base-url',
                        help='URL where Plex can fetch the JSON files (defaults to the local configuration)')
    parser.add_argument('--proxy-url', help='optional TVMC HTTP proxy for udp:// and rtp:// entries')
    parser.add_argument('--xmltv', type=Path, help='optional local XMLTV schedule matched by M3U tvg-id')
    parser.add_argument('--name', default='HOME_HUB IPTV', help='tuner name shown in Plex')
    parser.add_argument('--device-id', default='10500009', help='stable eight-digit hexadecimal tuner ID')
    args = parser.parse_args()

    if not re.fullmatch(r'[0-9a-fA-F]{8}', args.device_id):
        parser.error('--device-id must contain exactly eight hexadecimal digits')
    try:
        base_url = args.base_url
        if base_url is None:
            default = default_base_url()
            try:
                base_url = input(f'Plex tuner address [{default}]: ').strip() or default
            except EOFError:
                parser.error('enter a tuner address interactively or pass --base-url')
        if '://' not in base_url:
            base_url = f'http://{base_url}'
        base_url = parse_http_base(base_url)
        proxy_url = parse_http_base(args.proxy_url) if args.proxy_url else None
        entries = read_playlist(args.playlist, proxy_url)
        lineup = build_lineup(entries)
        guide = None
        if args.xmltv or any(logo for _, _, _, _, logo in entries):
            guide, _ = build_xmltv(entries, lineup, args.xmltv)
        write_export(args.output_dir, lineup, guide, base_url=base_url,
                     name=args.name, device_id=args.device_id)
    except (OSError, ValueError, ET.ParseError) as error:
        parser.exit(1, f'{parser.prog}: {error}\n')
    print(f'Exported {len(lineup)} channels to {args.output_dir}')
    if guide is not None:
        print('Exported xmltv.xml')


if __name__ == '__main__':
    main()
