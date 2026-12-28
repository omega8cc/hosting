<?php
/**
 * @file
 * A change made through the panel interface: done once, whole or not at all.
 *
 * The order is here and nowhere else, for every address that changes
 * something: the caller's name for the request, whether the panel takes
 * changes now, one change of a thing at a time, and one transaction that holds
 * the change, the record of who asked for it and the answer. Whoever sends the
 * same request again gets that answer, and nothing is done twice.
 */

/**
 * How long a call waits for another one to end, in seconds.
 */
define('HOSTING_API_WAIT', 3);

/**
 * How long a change may hold the thing it changes, in seconds.
 */
define('HOSTING_API_HOLD', 120);

/**
 * The most changes of one account, and the seconds they are counted over.
 */
define('HOSTING_API_WRITES', 60);
define('HOSTING_API_WRITES_WINDOW', 300);

/**
 * The most tries at an account's current password, and over how many seconds.
 */
define('HOSTING_API_TRIES', 10);
define('HOSTING_API_TRIES_WINDOW', 3600);

/**
 * Makes a change: the callback of a route that has "write" in it.
 *
 * The callback gets the request and returns an array with:
 * - data: the data of the answer. Nothing secret: it is stored.
 * - once: what is given in this answer alone and stored nowhere, if anything.
 * - object, task: the nodes the change made or changed, for the record.
 * It refuses or throws for anything else, and then nothing of it stays.
 *
 * @return array|object
 *   The answer.
 */
function hosting_api_write($route, $request) {
  $uid = $GLOBALS['user']->uid;
  $row = array(
    'uid' => $uid,
    'request_key' => hosting_api_request_key(),
    // With this server's key: what was sent can hold a password, and a plain
    // sum of a short one can be tried out.
    'body_hash' => hash_hmac('sha256', json_encode(array($request['address'], $request['args'], $request['body'])), hosting_api_box_key()),
    'operation' => $request['address'],
    'created' => REQUEST_TIME,
  );
  hosting_api_check_takes_changes();
  $lock = 'hosting_api:account:' . $uid;
  $read = array();
  if (isset($route['lock'])) {
    // Who may not do it learns nothing of who does.
    call_user_func($route['lock'][1]);
    $lock = 'hosting_api:' . $route['lock'][0];
  }
  elseif ($route['write'] !== 'account') {
    try {
      list($lock, $read) = hosting_api_write_about($route['write'], $request['args'][0]);
    }
    catch (HostingApiRefusal $e) {
      // This very request may have been what took it away.
      $earlier = hosting_api_earlier_answer($row);
      if ($earlier) {
        return $earlier;
      }
      throw $e;
    }
  }
  hosting_api_lock($lock);
  try {
    // Another change may have come first while this one waited: the person, the
    // sign-in, who may see what and the thing itself are read as they are now.
    $request['sign_in'] = hosting_api_resume_sign_in($request['token'], !empty($route['second step']));
    entity_get_controller('node')->resetCache($read);
    $answer = hosting_api_earlier_answer($row);
    if (!$answer) {
      if (!flood_is_allowed('hosting_api_write', HOSTING_API_WRITES, HOSTING_API_WRITES_WINDOW, $uid)) {
        hosting_api_refuse('too_many_writes');
      }
      // Outside the transaction: a refused change counts too.
      flood_register_event('hosting_api_write', HOSTING_API_WRITES_WINDOW, $uid);
      if (!empty($route['asks password'])) {
        // The panel's account form counts nothing, and a program is quicker.
        if (!flood_is_allowed('hosting_api_password', HOSTING_API_TRIES, HOSTING_API_TRIES_WINDOW, $uid)) {
          hosting_api_refuse('too_many_attempts', 'Too many tries. Try again later.');
        }
        flood_register_event('hosting_api_password', HOSTING_API_TRIES_WINDOW, $uid);
      }
      $answer = hosting_api_write_once($route, $request, $row);
      if (!empty($route['asks password'])) {
        flood_clear_event('hosting_api_password', $uid);
      }
    }
  }
  finally {
    lock_release($lock);
    // The words of the panel's forms are for its pages.
    drupal_get_messages();
    form_clear_error();
  }
  return $answer;
}

/**
 * The lock of what a change is about, and the nodes to read again behind it.
 *
 * A thing or a person this person may not see is not there, whoever works on it.
 */
function hosting_api_write_about($kind, $number) {
  if ($kind === 'person') {
    module_load_include('inc', 'hosting_api', 'hosting_api.people');
    hosting_api_person($number);
    // The one of that person's own changes: each saves the whole account.
    return array('hosting_api:account:' . $number, array());
  }
  module_load_include('inc', 'hosting_api', 'hosting_api.read');
  $node = hosting_api_node($number, $kind);
  // A task goes with what it is for: both queue tasks for that.
  $read = $node->type === 'task' ? array($node->rid, $node->nid) : array($node->nid);
  return array('hosting_api:object:' . $read[0], $read);
}

/**
 * Refuses while the panel takes no changes, of everybody, user 1 as well.
 */
function hosting_api_check_takes_changes() {
  $why = hosting_api_write_refusal();
  if ($why !== '') {
    hosting_api_refuse($why);
  }
}

/**
 * The caller's own name for the request, a UUID it makes for each action.
 */
function hosting_api_request_key() {
  $key = isset($_SERVER['HTTP_X_REQUEST_KEY']) ? strtolower($_SERVER['HTTP_X_REQUEST_KEY']) : '';
  if (!preg_match('/^[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}$/D', $key)) {
    hosting_api_refuse('request_key_missing');
  }
  return $key;
}

/**
 * Takes a lock if it is free.
 *
 * Asked for twice: a lock kept in Redis can be given to two who ask at the
 * same moment, and only the second question tells the one who has it not.
 */
function hosting_api_try_lock($name) {
  return lock_acquire($name, HOSTING_API_HOLD) && lock_acquire($name, HOSTING_API_HOLD);
}

/**
 * Takes a lock, or refuses when it is not free in time.
 */
function hosting_api_lock($name) {
  $end = microtime(TRUE) + HOSTING_API_WAIT;
  while (!hosting_api_try_lock($name)) {
    if (microtime(TRUE) >= $end) {
      hosting_api_refuse('still_running');
    }
    // Back as soon as it is free, and after a second at the latest.
    lock_wait($name, 1);
  }
}

/**
 * The answer this very request got before, or FALSE.
 */
function hosting_api_earlier_answer($row) {
  $kept = db_query('SELECT * FROM {hosting_api_request} WHERE uid = :uid AND request_key = :key', array(
    ':uid' => $row['uid'],
    ':key' => $row['request_key'],
  ))->fetchObject();
  if (!$kept) {
    return FALSE;
  }
  if (!hash_equals($kept->body_hash, $row['body_hash'])) {
    hosting_api_refuse('request_key_reused');
  }
  if ($kept->answer === NULL) {
    // Kept for a day; the record of what it led to is still there.
    return array(
      'ok' => TRUE,
      'repeated' => TRUE,
      'data' => array('object' => (int) $kept->object, 'task' => $kept->task ? array('nid' => (int) $kept->task) : NULL),
    );
  }
  $answer = json_decode($kept->answer);
  $answer->repeated = TRUE;
  return $answer;
}

/**
 * Makes the change and its record in one transaction.
 */
function hosting_api_write_once($route, $request, $row) {
  $transaction = db_transaction();
  try {
    $rid = hosting_api_insert_request($row);
    if ($rid) {
      $done = $route['callback']($request);
      // The panel may have begun to move meanwhile: the change would stay
      // behind in the database it leaves.
      hosting_api_check_takes_changes();
      $answer = array('ok' => TRUE, 'data' => $done['data']);
      db_update('hosting_api_request')
        ->fields(array(
          'object' => $done['object'],
          'task' => $done['task'],
          'http_code' => 200,
          'answer' => drupal_json_encode($answer),
        ))
        ->condition('rid', $rid)
        ->execute();
    }
  }
  catch (Exception $e) {
    hosting_api_undo($transaction);
    throw $e;
  }
  // PHP 7 and later.
  catch (Throwable $e) {
    hosting_api_undo($transaction);
    throw $e;
  }
  // The end of the transaction: a commit that fails throws here.
  unset($transaction);
  foreach (drupal_static('hosting_api_person_end_sessions', array()) as $uid) {
    hosting_api_person_end_sessions($uid);
  }
  if ($rid && !empty($done['once'])) {
    $answer['data'] = array_merge($answer['data'], $done['once']);
  }
  if (!$rid) {
    // The same key came in meanwhile for another thing, under another lock.
    $answer = hosting_api_earlier_answer($row);
    if (!$answer) {
      hosting_api_refuse('still_running');
    }
  }
  return $answer;
}

/**
 * Takes back everything the change has written.
 */
function hosting_api_undo($transaction) {
  try {
    $transaction->rollback();
  }
  catch (Exception $ignored) {
    // The database has ended it already.
  }
}

/**
 * Writes the record of the request, which takes its key.
 *
 * Another request with this key that is not finished holds the row: the
 * database waits for it as long as a call may wait, not as long as it would.
 *
 * @return int|false
 *   The number of the row, or FALSE when the key is taken.
 */
function hosting_api_insert_request($row) {
  $mysql = db_driver() === 'mysql';
  if ($mysql) {
    $wait = (int) db_query('SELECT @@SESSION.innodb_lock_wait_timeout')->fetchField();
    db_query('SET SESSION innodb_lock_wait_timeout = ' . HOSTING_API_WAIT);
  }
  try {
    return db_insert('hosting_api_request')->fields($row)->execute();
  }
  catch (PDOException $e) {
    if (isset($e->errorInfo[1]) && $e->errorInfo[1] == 1205) {
      hosting_api_refuse('still_running');
    }
    if (isset($e->errorInfo[0]) && $e->errorInfo[0] == '23000') {
      return FALSE;
    }
    throw $e;
  }
  finally {
    if ($mysql) {
      db_query('SET SESSION innodb_lock_wait_timeout = ' . $wait);
    }
  }
}
