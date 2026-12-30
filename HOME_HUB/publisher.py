"""Download XMLTV and publish the Plex files on a local daily schedule."""

import argparse
from dataclasses import dataclass
from datetime import datetime, time, timedelta
import fcntl
import gzip
import logging
import os
from pathlib import Path
import re
import shutil
from tempfile import TemporaryDirectory, mkdtemp
import time as clock
import tomllib
from urllib.error import HTTPError, URLError
from urllib.parse import urlsplit
from urllib.request import Request, urlopen
import xml.etree.ElementTree as ET
from zoneinfo import ZoneInfo
import zlib

from m3u_to_plex import build_lineup, build_xmltv, parse_http_base, read_playlist, write_export


MAX_EPG_BYTES = 128 * 1024 * 1024
FALLBACK_EPG_ID = '9999'


@dataclass(frozen=True)
class Settings:
    m3u_path: Path
    output_dir: Path
    epg_url: str
    timezone: ZoneInfo
    update_times: tuple[time, ...]
    base_url: str
    device_id: str
    name: str
    proxy_url: str | None
    publish_directly: bool
    include_logos: bool


def load_config(path):
    with path.open('rb') as config:
        data = tomllib.load(config)
    plex = data.get('plex', {})
    times = data['update_times']
    if (not isinstance(times, list) or len(times) != 3
            or any(not isinstance(value, str) or not re.fullmatch(r'[0-9]{2}:[0-9]{2}', value)
                   for value in times)
            or len(set(times)) != 3):
        raise ValueError('update_times must contain three distinct HH:MM strings')
    epg_url = data['epg_url']
    url = urlsplit(epg_url)
    if url.scheme not in ('http', 'https') or not url.hostname:
        raise ValueError('epg_url must be an HTTP(S) URL')
    device_id = plex.get('device_id', '10500009')
    if not re.fullmatch(r'[0-9a-fA-F]{8}', device_id):
        raise ValueError('plex.device_id must contain eight hexadecimal digits')
    proxy_url = plex.get('proxy_url')
    publish_directly = data.get('publish_directly', False)
    if not isinstance(publish_directly, bool):
        raise ValueError('publish_directly must be true or false')
    include_logos = plex.get('include_logos', True)
    if not isinstance(include_logos, bool):
        raise ValueError('plex.include_logos must be true or false')
    return Settings(
        m3u_path=path.parent / data['m3u_path'],
        output_dir=path.parent / data['output_dir'],
        epg_url=epg_url,
        timezone=ZoneInfo(data['timezone']),
        update_times=tuple(sorted(time.fromisoformat(value) for value in times)),
        base_url=parse_http_base(plex['base_url']),
        device_id=device_id,
        name=plex.get('name', 'HOME_HUB IPTV'),
        proxy_url=parse_http_base(proxy_url) if proxy_url else None,
        publish_directly=publish_directly,
        include_logos=include_logos,
    )


def download_epg(url, destination):
    request = Request(url, headers={'User-Agent': 'HOME_HUB/1.0'})
    downloaded = destination.with_name('upstream')
    try:
        with urlopen(request, timeout=60) as response, downloaded.open('wb') as file:
            total = 0
            while chunk := response.read(64 * 1024):
                total += len(chunk)
                if total > MAX_EPG_BYTES:
                    raise ValueError('EPG download exceeds 128 MiB')
                file.write(chunk)
    except HTTPError as error:
        raise ValueError(f'EPG server returned HTTP {error.code}') from None
    except URLError as error:
        raise ValueError(f'EPG download failed ({type(error.reason).__name__})') from None

    with downloaded.open('rb') as file:
        compressed = file.read(2) == b'\x1f\x8b'
    if not compressed:
        downloaded.replace(destination)
        return
    with gzip.open(downloaded, 'rb') as source, destination.open('wb') as dest:
        total = 0
        while chunk := source.read(64 * 1024):
            total += len(chunk)
            if total > MAX_EPG_BYTES:
                raise ValueError('uncompressed EPG exceeds 128 MiB')
            dest.write(chunk)


def publish_files(settings, lineup, guide):
    output = settings.output_dir

    def write_release(directory):
        write_export(directory, lineup, guide, base_url=settings.base_url,
                     name=settings.name, device_id=settings.device_id)
        with (directory / 'xmltv.xml').open('rb') as source:
            with gzip.open(directory / 'xmltv.xml.gz', 'wb', compresslevel=6) as compressed:
                shutil.copyfileobj(source, compressed)

    if settings.publish_directly:
        with TemporaryDirectory(prefix='.home-hub-', dir=output) as temporary:
            stage = Path(temporary)
            write_release(stage)
            for filename in ('xmltv.xml', 'xmltv.xml.gz', 'lineup.json', 'lineup_status.json', 'discover.json'):
                (stage / filename).replace(output / filename)
        return

    versions = output / '.versions'
    versions.mkdir(exist_ok=True)
    current = output / 'current'
    previous = os.readlink(current) if current.is_symlink() else None
    if current.exists() and previous is None:
        raise ValueError('output/current must be absent or a symlink managed by HOME_HUB')
    version = Path(mkdtemp(prefix='release-', dir=versions))
    target = str(version.relative_to(output))
    pending = output / f'.current-{version.name}'
    try:
        write_release(version)
        version.chmod(0o755)
        pending.symlink_to(target, target_is_directory=True)
        pending.replace(current)
    except Exception:
        pending.unlink(missing_ok=True)
        shutil.rmtree(version, ignore_errors=True)
        raise

    for old in versions.glob('release-*'):
        if str(old.relative_to(output)) not in (target, previous) and not old.is_symlink():
            try:
                shutil.rmtree(old)
            except OSError as error:
                logging.warning('Could not remove old release %s: %s', old.name, error)


def publish(settings):
    output = settings.output_dir
    output.mkdir(parents=True, exist_ok=True)
    with (output / '.publish.lock').open('a') as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError as error:
            raise ValueError('a publication is already in progress') from error

        entries = read_playlist(settings.m3u_path, settings.proxy_url)
        # Keep number assignment independent of playlist order, including duplicate tvg-ids.
        entries.sort(key=lambda entry: (entry[1] or '', entry[0], entry[3], entry[2]))
        lineup = build_lineup(entries)
        with TemporaryDirectory(prefix='home-hub-epg-') as temporary:
            source_path = Path(temporary) / 'epg.xml'
            download_epg(settings.epg_url, source_path)
            guide, matched = build_xmltv(entries, lineup, source_path,
                                         fallback_id=FALLBACK_EPG_ID,
                                         include_logos=settings.include_logos)

        publish_files(settings, lineup, guide)
        logging.info('Published %d channels, %d logos, %d direct EPG matches and %d using fallback %s',
                     len(lineup), len(guide.findall('./channel/icon')),
                     len(matched), len(lineup) - len(matched), FALLBACK_EPG_ID)


def next_update(now, times):
    for update_time in times:
        candidate = datetime.combine(now.date(), update_time, now.tzinfo)
        if candidate > now:
            return candidate
    return datetime.combine(now.date() + timedelta(days=1), times[0], now.tzinfo)


def run_publication(settings):
    try:
        publish(settings)
    except (OSError, ValueError, EOFError, ET.ParseError, zlib.error) as error:
        logging.error('Publication failed: %s', error)
        return False
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--config', type=Path, default=Path('/data/config.toml'))
    parser.add_argument('--once', action='store_true', help='publish immediately and exit')
    args = parser.parse_args()
    logging.basicConfig(level=logging.INFO, format='%(asctime)s %(levelname)s %(message)s')
    try:
        settings = load_config(args.config)
    except (OSError, ValueError, KeyError, TypeError) as error:
        parser.exit(2, f'Invalid configuration: {error}\n')

    if args.once:
        return 0 if run_publication(settings) else 1

    while True:
        due = next_update(datetime.now(settings.timezone), settings.update_times)
        logging.info('Next publication at %s', due.isoformat())
        while (remaining := due.timestamp() - clock.time()) > 0:
            clock.sleep(min(remaining, 60))
        run_publication(settings)


if __name__ == '__main__':
    raise SystemExit(main())
