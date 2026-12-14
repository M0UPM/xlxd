<?php
/**
 * tetrapeers.php — TETRA (Brew) Peers page (dashboard2)
 *
 * Displays TETRA subscribers connected to xlxd's built-in Brew server,
 * parsed from the xlxd systemd journal (register/deregister events).
 * Enabled via $PageOptions['TETRAPeerPage']['Show'] = true in config.inc.php.
 */

if (empty($PageOptions['TETRAPeerPage']['Show'])) {
    if (!empty($PageOptions['TETRAPeerPage']['NoBrewServer'])) {
        echo '<p class="text-muted">The Brew (TETRA) server is not active on this host.</p>';
    } else {
        echo '<p class="text-muted">This page is not enabled.</p>';
    }
    return;
}

require_once('./pgs/parse_journal_peers.php');

if (!isset($TETRAPeers) || !is_array($TETRAPeers)) {
    $TETRAPeers = ParseBrewPeers($PageOptions['TETRAPeerPage']);
}

$__peers     = $TETRAPeers;
$__peerLabel = 'TETRA Subscriber';
$__pageSlug  = 'tetrapeers';
$ipModus     = $PageOptions['RepeatersPage']['IPModus'];
$maskChar    = $PageOptions['RepeatersPage']['MasqueradeCharacter'];

$Reflector->LoadFlags();

require('./pgs/render_journal_peers.php');
?>
