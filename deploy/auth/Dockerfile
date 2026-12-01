# Login-Dienst: eigene Anmeldeseite, Sitzung, Abmelden. Nur Python-Standardbibliothek, keine Fremdpakete.
FROM python:3.12-alpine

ENV PYTHONDONTWRITEBYTECODE=1 \
    PYTHONUNBUFFERED=1

WORKDIR /app
COPY server.py /app/server.py
COPY static/ /app/static/

RUN chmod -R a+rX /app

USER 10002:10002
EXPOSE 9091
CMD ["python", "/app/server.py"]
