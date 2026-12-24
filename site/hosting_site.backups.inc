<?php
/**
 * @file
 * Site backup functions.
 */

/**
 * Confirmation form for site backups.
 *
 * @see hosting_task_confirm_form().
 */
function hosting_task_backup_form($node) {
  $form['description'] = array(
    '#title' => t('Description'),
    '#type' => 'textfield',
    '#required' => FALSE,
    '#weight' => '-1',
    '#description' => "Describe the reasons for creating this backup.",
  );

  $form['backup_mode'] = array(
    '#type' => 'radios',
    '#required' => TRUE,
    '#title' => t('Backup Mode'),
    '#options' => array(
      'backup_mysqldump_only' => t('Classic single file mysqldump only'),
      'site_files_without_db_backup' => t('Site files without any DB'),
      'site_files_with_mysqldump' => t('Site files with classic mysqldump DB'),
    ),
    '#default_value' => isset($form_state['values']['backup_mode']) ? $form_state['values']['backup_mode'] : 'site_files_with_mysqldump',
    '#description' => t("Select the components to include in this backup archive. The pre-selected 'Site files with classic mysqldump DB' option produces a complete backup the Site Restore task brings back whole, files and database together; a database-only or files-only backup restores exactly what it contains and is labelled as partial in the backup lists. This backup process will bypass the ~/static/control/MyQuick.info file but you can still use the Fast DB Backups provided by this file for other Ægir tasks. This allows you to choose an additional manual backup mode that fits your needs. After the backup is created, you can export it from the Backups tab on the site node and download it to your PC."),
  );

  return $form;
}

/**
 * Add a site backup record.
 *
 * Builds a list of backups of the site that have been generated.
 */
function hosting_site_add_backup($site, $web_server, $filename, $description = '', $size = '', $backup_mode = '') {
  $fields = array(
    'site' => $site,
    'web_server' => $web_server,
    'filename' => $filename,
    'description' => $description,
    'size' => $size,
    'timestamp' => REQUEST_TIME,
  );
  // Survive the code-before-updatedb window of an upgrade.
  if ($backup_mode !== '' && db_field_exists('hosting_site_backups', 'backup_mode')) {
    $fields['backup_mode'] = $backup_mode;
  }
  $id = db_insert('hosting_site_backups')
  ->fields($fields)
  ->execute();
  return $id;
}

/**
 * Extract the backup mode the backend actually applied, allowlisted.
 *
 * The task_args value is the frontend's REQUEST; the backend publishes
 * backup_mode in its returned context only when it resolved one, and
 * publishes nothing when it fell back to the modeless path (or skipped
 * mode handling entirely, as on hostmaster). Recording the request would
 * label a degraded archive with a mode it does not have. Allowlisted here
 * because CLI/API-supplied values otherwise reach the table unvalidated -
 * an unknown string mislabels the row and an over-long one aborts the
 * insert, losing the backup record entirely.
 */
function hosting_site_backup_mode_from_context($data) {
  if (empty($data['context']['backup_mode'])) {
    return '';
  }
  $applied_mode = trim((string) $data['context']['backup_mode']);
  $known_modes = array(
    'backup_mysqldump_only',
    'site_files_without_db_backup',
    'site_files_with_mysqldump',
  );
  return in_array($applied_mode, $known_modes, TRUE) ? $applied_mode : '';
}

/**
 * Delete a site backup record
 */
function hosting_site_delete_backup($bid) {
  db_delete('hosting_site_backups')
    ->condition('bid', $bid)
    ->execute();
}

/**
 * Get a site backup record
 */
function hosting_site_get_backup($bid) {
  return db_query("SELECT bid, site, web_server, filename, description, size, timestamp FROM {hosting_site_backups} WHERE bid = :bid", array(':bid' => $bid))->fetchAssoc();
}

/**
 * Return an array with site backup IDs as keys, and file paths as values.
 */
function hosting_site_get_backups($nid) {
  return db_query("SELECT bid, filename FROM {hosting_site_backups} WHERE site = :nid", array(':nid' => $nid))->fetchAllKeyed();
}


/**
 * The backups a task names that are recorded as backups of its site.
 *
 * @param int $nid
 *   The nid of the site.
 * @param array $named
 *   File paths by backup ID, as a backup-delete task has them.
 *
 * @return array
 *   Those of them that are recorded so, both ID and path.
 */
function hosting_site_own_backups($nid, $named) {
  return array_intersect_assoc((array) $named, hosting_site_get_backups($nid));
}

/**
 * Whether the backups a task names are the site's own.
 *
 * Asked for every task as it is queued; the runner asks again as it starts.
 *
 * @return bool
 *   TRUE for a task that names no backup to restore or delete.
 */
function hosting_site_task_backups_are_own($nid, $type, $args) {
  if ($type == 'restore') {
    $backups = hosting_site_get_backups($nid);
    return isset($args['bid']) && is_scalar($args['bid']) && isset($backups[$args['bid']]);
  }
  if ($type == 'backup-delete') {
    // A backup left unticked has 0 for its path.
    $named = array_filter((array) $args);
    return $named && count($named) == count(hosting_site_own_backups($nid, $named));
  }
  return TRUE;
}

/**
 * Retrieve a list of backup generated for a site.
 *
 * @param site
 *   The node if of the site backups are being retrieved for
 * @return
 *   An associative array of backups existing for the site, indexed by bid and sorted reverse chronologically.
 */
function hosting_site_backup_list($site) {
  // Survive the code-before-updatedb window of an upgrade.
  $has_mode = db_field_exists('hosting_site_backups', 'backup_mode');
  $result = db_query("SELECT bid, description, size, timestamp" . ($has_mode ? ", backup_mode" : "") . " FROM {hosting_site_backups} WHERE site = :site ORDER BY timestamp DESC", array(':site' => $site));
  // Partial backups look identical to full ones in this list; labelling them
  // is what keeps a DB-only archive from being restored in the belief it
  // carries the site files.
  $mode_notes = array(
    'backup_mysqldump_only' => t('database only, no site files'),
    'site_files_without_db_backup' => t('site files only, no database'),
  );
  $backups = array();
  foreach ($result as $object) {
    #needs to be cleaned up. but i am NOT generating a theme func for this right now.
    $note = '';
    if ($has_mode && !empty($object->backup_mode) && isset($mode_notes[$object->backup_mode])) {
      $note = ' - <em>' . $mode_notes[$object->backup_mode] . '</em>';
    }
    $backups[$object->bid] = '<strong>' . format_date($object->timestamp) . '</strong> - ' . format_size($object->size) . ' - ' . filter_xss($object->description) . $note;
  }
  return $backups;
}

/**
 * Implements hosting_task_TASK_TYPE_form_validate().
 */
function hosting_task_backup_delete_form_validate($form, &$form_state) {
  if (isset($form['parameters']['no_backups'])) {
    form_set_error('no_backups', t('There are no valid backups available.'));
  }
  // Filter out unchecked backups.
  if (isset($form_state['values']['parameters'])) {
    $form_state['values']['parameters'] = array_filter($form_state['values']['parameters']);
    if (!count($form_state['values']['parameters'])) {
      form_set_error('no_backups', t('No backups were selected for deletion.'));
    }
  }
}

/**
 * Implements hosting_task_TASK_TYPE_form().
 */
function hosting_task_backup_delete_form($node) {
  $list = hosting_site_backup_list($node->nid);
  if (count($list)) {
    foreach ($list as $bid => $info) {
      $backup = hosting_site_get_backup($bid);
      $form[$bid] = array(
        '#type' => 'checkbox',
        '#title' => $info,
        '#return_value' => $backup['filename'],
      );
    }
  }
  else {
    $form['no_backups'] = array(
      '#type' => 'item',
      '#title' => t('Backups'),
      '#markup' => t('There are no valid backups available.')
    );
  }
  return $form;
}

/**
 * Implements hook_form_FORM_ID_alter().
 */
function hosting_site_form_hosting_task_confirm_form_alter(&$form, &$form_state) {
  $node = $form_state['build_info']['args'][0];
  if($node->type == 'site' && $form['task']['#value'] == 'delete') {
    $backups = hosting_site_get_backups($node->nid);
    if (!empty($backups) && variable_get('hosting_delete_backups', 'never') == 'prompt') {
      $form['delete_backups'] = array(
        '#type' => 'checkbox',
        '#title' => t('Delete site backups'),
        '#description' => t('WARNING: Checking this box will delete all backups for the site.'),
      );
      // Push the submit handler to the beginning, so that backups are deleted
      // prior to the site itself. This results in keeping the pre-delete
      // backup.
    }
    elseif (variable_get('hosting_delete_backups', 'never') == 'always') {
      $form['delete_backups'] = array(
        '#markup' => 'Note that all backups for this site will be deleted, except for the final pre-delete backup.',
      );
    }
    array_unshift($form['#submit'], 'hosting_site_delete_site_task_submit');
  }
}

/**
 * Submit handler for site delete form for deleting backups.
 */
function hosting_site_delete_site_task_submit($form, $form_state){
  $delete = isset($form_state['values']['delete_backups']) ? $form_state['values']['delete_backups'] : FALSE ;
  if ($delete || variable_get('hosting_delete_backups', 'never') == 'always') {
    $nid = $form_state['values']['nid'];
    $backups = hosting_site_get_backups($nid);
    if (!empty($backups)) {
      hosting_add_task($nid, 'backup-delete', $backups);
    }
  }
}

/**
 * Implements hook_form_FORM_ID_alter().
 */
function hosting_site_form_hosting_settings_alter(&$form, &$form_state) {
  $form['hosting_delete_backups'] = array(
    '#title' => t('Automatically delete backups'),
    '#description' => t("When a site is deleted, should the site's backups also be deleted? Note that the final, pre-delete backup will remain."),
    '#type' => 'radios',
    '#options' => array(
      'always' => t('Always'),
      'prompt' => t('Prompt'),
      'never' => t('Never'),
    ),
    '#default_value' => variable_get('hosting_delete_backups', 'never'),
  );
}
