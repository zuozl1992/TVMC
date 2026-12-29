FROM python:3.13-slim

RUN apt-get update \
    && apt-get install -y --no-install-recommends tzdata \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app
COPY m3u_to_plex.py publisher.py ./

ENV PYTHONUNBUFFERED=1
ENTRYPOINT ["python", "/app/publisher.py"]
