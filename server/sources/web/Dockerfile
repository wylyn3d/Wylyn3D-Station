FROM nginx:1.27-alpine

COPY nginx.conf /etc/nginx/conf.d/default.conf
COPY makerworld_import.js /usr/share/nginx/html/makerworld_import.js
COPY pipeline_eligibility.js /usr/share/nginx/html/pipeline_eligibility.js
COPY makerworld_go.js /usr/share/nginx/html/makerworld_go.js
COPY index.html /usr/share/nginx/html/index.html
COPY styles.css /usr/share/nginx/html/styles.css
COPY app.js /usr/share/nginx/html/app.js
COPY r16_create_guard.js /usr/share/nginx/html/r16_create_guard.js
COPY spool_page.css /usr/share/nginx/html/spool_page.css
COPY spool_page.js /usr/share/nginx/html/spool_page.js
# WYLYN3D_PWA_SHARE_TARGET_V1
COPY manifest.webmanifest /usr/share/nginx/html/manifest.webmanifest
COPY share-target.html /usr/share/nginx/html/share-target.html
COPY share_receiver.js /usr/share/nginx/html/share_receiver.js
COPY pwa_register.js /usr/share/nginx/html/pwa_register.js
COPY sw.js /usr/share/nginx/html/sw.js
COPY icon-192.png /usr/share/nginx/html/icon-192.png
COPY icon-512.png /usr/share/nginx/html/icon-512.png
# P25C: ancienne CA locale exclue; installer son propre TLS hors image

# WYLYN3D_APP_TABS_V1
COPY tabs.js /usr/share/nginx/html/tabs.js
COPY tabs.css /usr/share/nginx/html/tabs.css
COPY printer_light_quick.js /usr/share/nginx/html/printer_light_quick.js
COPY queue_manager.js /usr/share/nginx/html/queue_manager.js
COPY archive_manager.js /usr/share/nginx/html/archive_manager.js
COPY history_status_filters.js /usr/share/nginx/html/history_status_filters.js

# WYLYN3D WEB BAM/MULTI CONFIG V1
COPY bambuddy_board.js /usr/share/nginx/html/bambuddy_board.js
COPY printer_setup.js /usr/share/nginx/html/printer_setup.js

# W3 WEB AUTH PHASE 5A
COPY web_auth.js /usr/share/nginx/html/web_auth.js
COPY web_auth.css /usr/share/nginx/html/web_auth.css

# W3 AUTH PHASE 5B : CSRF same-origin sur requetes navigateur
COPY web_auth_fetch.js /usr/share/nginx/html/web_auth_fetch.js

# W3 Phase 5D: browser-approved station enrollment
COPY station_pairing.js /usr/share/nginx/html/station_pairing.js
COPY station_pairing.css /usr/share/nginx/html/station_pairing.css

# W3 session expired prompt
COPY session_prompt.js /usr/share/nginx/html/session_prompt.js
COPY session_prompt.css /usr/share/nginx/html/session_prompt.css

COPY w3_destinations.js /usr/share/nginx/html/w3_destinations.js

# P27I-R2 static resource permissions
RUN find /usr/share/nginx/html -type d -exec chmod 0755 {} + && find /usr/share/nginx/html -type f -exec chmod 0644 {} +
