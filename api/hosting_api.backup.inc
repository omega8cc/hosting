<?php
/**
 * @file
 * Getting a backup out of the panel through the panel interface.
 *
 * As on the site's Backups page: a task makes the file ready, it is read, and
 * another task takes it away again. A backup is named by its number, together
 * with its site; where its file lies is neither taken nor told. Making,
 * restoring and deleting one are tasks like others, see hosting_api.task.inc.
 */

module_load_include('inc', 'hosting_api', 'hosting_api.read');

/**
 * How much of a file is in memory at a time, in bytes.
 */
define('HOSTING_API_PART', 65536);

/**
 * POST sites/<nid>/backups/<bid>/export: makes the file ready to be read.
 */
function hosting_api_backup_export($request) {
  list($site, $backup) = hosting_api_backup_named($request);
  hosting_api_backup_check_no_task($site);
  if (hosting_api_backup_file($backup)) {
    // The panel's page offers it for download then, and no other export.
    return array('object' => $site->nid, 'task' => 0, 'data' => array('result' => 'ready', 'task' => NULL));
  }
  return hosting_api_backup_queue($site, 'export_backup', array('backup' => $backup['filename']));
}

/**
 * POST sites/<nid>/backups/<bid>/export/remove: the file is not needed ready.
 *
 * The page does this by itself after a download. Here the caller says so, once
 * it has the whole file: reading changes nothing. BOA removes what is forgotten.
 */
function hosting_api_backup_export_remove($request) {
  list($site, $backup) = hosting_api_backup_named($request);
  hosting_api_backup_check_no_task($site);
  $file = hosting_api_backup_file($backup);
  if (!$file) {
    hosting_api_refuse('not_found', 'This backup is not ready for download.');
  }
  return hosting_api_backup_queue($site, 'remove_export_backup', array('export' => $file));
}

/**
 * GET sites/<nid>/backups/<bid>/file: the file itself, not JSON.
 *
 * Whoever may not read it, or asks for one that is not ready, gets the usual
 * JSON. The panel's PHP ends every call after some minutes, 180 seconds on a
 * BOA server: a file that ends early is shorter than its Content-Length says,
 * and "from" in the query, the number of bytes that are there already, gives
 * the rest of it. The web server passes no Range header on.
 */
function hosting_api_backup_read($request) {
  list(, $backup) = hosting_api_backup_named($request);
  $path = hosting_api_backup_file($backup);
  $file = $path ? @fopen($path, 'rb') : FALSE;
  $facts = $file ? fstat($file) : FALSE;
  if (!$facts) {
    hosting_api_refuse('not_found', 'This backup is not ready for download. Export it first.');
  }
  $from = 0;
  if (isset($request['query']['from'])) {
    $from = $request['query']['from'];
    if (!preg_match('/^\d{1,15}$/D', $from) || $from >= $facts['size']) {
      hosting_api_refuse('bad_request', 'The field from takes a number of bytes, fewer than the file has.');
    }
    $from = (int) $from;
    fseek($file, $from);
    drupal_add_http_header('Content-Range', 'bytes ' . $from . '-' . ($facts['size'] - 1) . '/' . $facts['size']);
  }
  while (ob_get_level()) {
    ob_end_clean();
  }
  drupal_add_http_header('Status', $from ? '206 Partial Content' : '200 OK');
  drupal_add_http_header('Content-Type', 'application/octet-stream');
  drupal_add_http_header('Content-Length', $facts['size'] - $from);
  drupal_add_http_header('Content-Disposition', 'attachment; filename="' . preg_replace('/[^\w.-]/', '_', basename($path)) . '"');
  drupal_add_http_header('X-Content-Type-Options', 'nosniff');
  hosting_api_no_cache();
  drupal_send_headers();
  // Whoever stops reading ends this too: PHP goes no further then.
  while (!feof($file)) {
    $part = fread($file, HOSTING_API_PART);
    if ($part === FALSE) {
      break;
    }
    print $part;
    flush();
  }
  fclose($file);
  drupal_exit();
}

/**
 * GET sites/<nid>/backups/<bid>/place: where the web server finds the file.
 *
 * For the program alone, which lets the web server send it: the account's
 * folder for exports holds one of a random name, and nobody else is told it.
 */
function hosting_api_backup_place($request) {
  list(, $backup) = hosting_api_backup_named($request);
  $path = hosting_api_backup_file($backup);
  if (!$path) {
    hosting_api_refuse('not_found', 'This backup is not ready for download. Export it first.');
  }
  $folder = hosting_api_account_folder() . '/backup-exports/';
  $place = strpos($path, $folder) === 0 ? substr($path, strlen($folder)) : '';
  if (!preg_match('#^[A-Za-z0-9_-]+/[^/]+$#D', $place)) {
    hosting_api_refuse('not_found', 'The web server cannot send this file. Read it through the interface.');
  }
  return array('place' => $place);
}

/**
 * Whether this person may take a site's backups out of the panel.
 */
function hosting_api_backup_may_read($site) {
  return module_exists('hosting_site_backup_manager') && user_access('download site backups') && !hosting_api_is_panel($site);
}

/**
 * The site and the backup a path names.
 *
 * A backup of another site is not there, whoever asks.
 *
 * @return array
 *   The site's node and the row of the backup.
 */
function hosting_api_backup_named($request) {
  $site = hosting_api_node($request['args'][0], 'site');
  if (!hosting_api_backup_may_read($site)) {
    hosting_api_refuse('not_allowed');
  }
  $backup = hosting_site_get_backup($request['args'][1]);
  if (!$backup || $backup['site'] != $site->nid) {
    hosting_api_refuse('not_found');
  }
  return array($site, $backup);
}

/**
 * Where the file of an exported backup is, or FALSE while there is none.
 */
function hosting_api_backup_file($backup) {
  $folder = variable_get('aegir_backup_export_path', '/var/aegir/backup-exports');
  $file = $folder . '/' . basename($backup['filename']);
  // An export is a second name of the file, never a link to it.
  return is_file($file) && !is_link($file) ? $file : FALSE;
}

/**
 * Refuses while a task works with the site's backups, as the page does, and
 * for a deleted site, for which the queue runs none.
 */
function hosting_api_backup_check_no_task($site) {
  if ($site->site_status == HOSTING_SITE_DELETED) {
    hosting_api_refuse('not_allowed', 'The site is deleted: no task is run for it.');
  }
  $task = hosting_api_backup_task($site->nid);
  if ($task) {
    hosting_api_refuse('already_waiting', 'A task for the backups of this site has not ended yet.', array(), array('task' => hosting_api_task_shown(node_load($task))));
  }
}

/**
 * The task that works with the backups of a site now or waits to, or FALSE.
 */
function hosting_api_backup_task($nid) {
  foreach (array('backup-delete', 'restore', 'export_backup', 'remove_export_backup') as $type) {
    $task = hosting_task_outstanding($nid, $type);
    if ($task) {
      return $task;
    }
  }
  return FALSE;
}

/**
 * Queues one of the two tasks the panel has for exported backups.
 */
function hosting_api_backup_queue($site, $type, $args) {
  module_load_include('inc', 'hosting_api', 'hosting_api.task');
  return hosting_api_task_done($site->nid, hosting_add_task($site->nid, $type, $args));
}
