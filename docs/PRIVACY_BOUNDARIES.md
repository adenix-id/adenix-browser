# Adenix Browser — Privacy Boundaries

## 1. Zero-Telemetry Policy
- No background telemetry pings.
- No analytics on local internal pages (`adenix://newtab`, `adenix://settings`).
- No transmitting user typed URLs to third-party ad networks or data brokers.
- Search queries sent only to the user-selected search engine upon pressing Enter.

## 2. Profile Partitioning
- **Standard Profile:** Persistent cookies, history, and cache.
- **Private Profile:** Session-only cookies and cache held in a volatile scratch directory; purged completely upon window close.
- **Onion Profile:** Strict proxy routing, no history writing, separate cache and cookie jars.
