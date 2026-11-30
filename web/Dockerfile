# Grue web image: build/web (from `make web`) served by nginx.
# Built and published by .github/workflows/publish-web.yml; the VPS only
# pulls it (see the sohl-server repo's "Web app deployment" pattern).
#
# Layers are ordered from least to most often changed. Docker layers are
# content-addressed, so when only the game code changes, the server
# re-downloads a few hundred KB, not the ~165MB speech model.
FROM nginx:alpine

COPY web/deploy/nginx.conf /etc/nginx/conf.d/default.conf

COPY build/web/models/ /srv/grue/models/
COPY build/web/narration/ /srv/grue/narration/
COPY build/web/vendor/ /srv/grue/vendor/
COPY build/web/grue.wasm build/web/grue.js /srv/grue/
COPY build/web/speech/ /srv/grue/speech/
COPY build/web/icons/ /srv/grue/icons/
COPY build/web/index.html build/web/app.js build/web/tts-worker.js /srv/grue/
