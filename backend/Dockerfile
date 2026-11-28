# Build context: repository root (the gRPC client is generated from ../proto).
#   docker build -f backend/Dockerfile -t terravision-api .
FROM mcr.microsoft.com/dotnet/sdk:8.0 AS build
WORKDIR /src
COPY proto proto
COPY backend backend
RUN dotnet test backend/tests/Terravision.Tests/Terravision.Tests.csproj -c Release \
 && dotnet publish backend/src/Terravision.Api/Terravision.Api.csproj -c Release -o /app --no-self-contained

FROM mcr.microsoft.com/dotnet/aspnet:8.0
WORKDIR /app
COPY --from=build /app .
ENV ASPNETCORE_URLS=http://+:8080
EXPOSE 8080
USER app
ENTRYPOINT ["dotnet", "Terravision.Api.dll"]
