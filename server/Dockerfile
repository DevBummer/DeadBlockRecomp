FROM python:3.12-slim
WORKDIR /app
COPY deadblock_server.py .
EXPOSE 27048
CMD ["python", "-u", "deadblock_server.py", "--host", "0.0.0.0", "--port", "27048"]
