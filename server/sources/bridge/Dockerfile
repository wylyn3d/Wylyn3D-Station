# P25C brouillon : uniquement des copies de fichiers explicitement autorisees
FROM python:3.12-slim
WORKDIR /app
COPY requirements.txt /app/requirements.txt
RUN pip install --no-cache-dir -r /app/requirements.txt
COPY app.py /app/app.py
COPY w3_public_network.py /app/w3_public_network.py
COPY mobile_archive_management.py /app/mobile_archive_management.py
COPY mobile_makerworld_import.py /app/mobile_makerworld_import.py
COPY mobile_pipeline_eligibility.py /app/mobile_pipeline_eligibility.py
COPY mobile_printer_light.py /app/mobile_printer_light.py
COPY mobile_queue_management.py /app/mobile_queue_management.py
COPY mobile_real_nfc_demo.py /app/mobile_real_nfc_demo.py
COPY offline_recovery.py /app/offline_recovery.py
COPY w3_live_scale.py /app/w3_live_scale.py
COPY w3_nfc_authoritative.py /app/w3_nfc_authoritative.py
COPY w3_uid_release_guard.py /app/w3_uid_release_guard.py
COPY w3_create_intent_guard.py /app/w3_create_intent_guard.py
COPY w3_create_intent_flow.py /app/w3_create_intent_flow.py
COPY w3_r15_quick_create.py /app/w3_r15_quick_create.py
COPY w3_spool_destinations.py /app/w3_spool_destinations.py
COPY w3_station_pairing.py /app/w3_station_pairing.py
COPY w3_station_scope.py /app/w3_station_scope.py
COPY w3_web_auth.py /app/w3_web_auth.py
COPY w3_web_guard.py /app/w3_web_guard.py
COPY w3_weight_p10.py /app/w3_weight_p10.py
CMD ["uvicorn", "app:app", "--host", "0.0.0.0", "--port", "18110"]
