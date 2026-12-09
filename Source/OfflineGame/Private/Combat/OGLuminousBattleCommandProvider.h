#pragma once

// Compatibility adapter for the existing native character-specific executors.
// Registering these factories does not load or require their authored content.
bool RegisterLuminousBattleCommandProviders();
void UnregisterLuminousBattleCommandProviders();
